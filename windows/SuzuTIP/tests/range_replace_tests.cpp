// 光标换词的替换（ime-246）。用系统里真实的 TSF，宿主是下面的假文本框。
#include <initguid.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <msctf.h>
#include <olectl.h>
#include <textstor.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "edit_session.h"
#include "range_replace.h"

namespace {

using namespace suzu::win::tip;

int g_failures = 0;
void Expect(bool ok, const char* what, const std::wstring& got = L"") {
  if (ok) return;
  char u8[256] = "";
  WideCharToMultiByte(CP_UTF8, 0, got.c_str(), -1, u8, sizeof(u8), nullptr, nullptr);
  std::printf("FAIL: %s（得到：%s）\n", what, u8);
  g_failures++;
}

// 页面里真正的文字。宿主只能通过这几个动作改它，与 Chromium 的 TextInputClient 对应。
struct Page {
  std::wstring text;
  size_t caret = 0;
  bool composing = false;
  size_t from = 0, to = 0;

  void DeleteBefore(size_t n) {
    n = std::min(n, caret);
    text.erase(caret - n, n);
    caret -= n;
  }
  void Insert(const std::wstring& s) {  // 有组字时换掉组字，否则插在光标处
    if (!composing) from = to = caret;
    text.replace(from, to - from, s);
    caret = from + s.size();
    composing = false;
  }
};

// chromium=true：照 ui/base/ime/win/tsf_text_store.cc 的规则，在编辑锁释放后把缓冲里的改动转成页面动作。
// false：改动直接生效，如 RichEdit。
class Host final : public ITextStoreACP, public ITfContextOwnerCompositionSink, public ITfTextEditSink {
 public:
  Host(bool chromium, std::wstring text, size_t caret) : chromium_(chromium) {
    page.text = std::move(text);
    page.caret = caret;
    Reload();
  }
  Page page;
  bool refuse_composition = false;
  LONG sel_start = 0, sel_end = 0;

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITextStoreACP) *ppv = static_cast<ITextStoreACP*>(this);
    else if (riid == IID_ITfContextOwnerCompositionSink) *ppv = static_cast<ITfContextOwnerCompositionSink*>(this);
    else if (riid == IID_ITfTextEditSink) *ppv = static_cast<ITfTextEditSink*>(this);
    return *ppv ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // 由测试函数持有
  STDMETHODIMP_(ULONG) Release() override { return 1; }

  STDMETHODIMP AdviseSink(REFIID, IUnknown* unk, DWORD) override {
    if (sink_) sink_->Release();
    sink_ = nullptr;
    return unk->QueryInterface(IID_ITextStoreACPSink, reinterpret_cast<void**>(&sink_));
  }
  STDMETHODIMP UnadviseSink(IUnknown*) override {
    if (sink_) sink_->Release();
    sink_ = nullptr;
    return S_OK;
  }
  STDMETHODIMP RequestLock(DWORD flags, HRESULT* result) override {
    if (lock_ != 0) {
      if (flags & TS_LF_SYNC) { *result = TS_E_SYNCHRONOUS; return S_OK; }
      queued_ = flags & TS_LF_READWRITE;
      *result = TS_S_ASYNC;
      return S_OK;
    }
    const size_t old = page.composing ? comp_start_ : static_cast<size_t>(sel_start);
    started_ = inserted_ = false;
    lock_ = flags & TS_LF_READWRITE;
    *result = sink_->OnLockGranted(lock_);
    while (queued_ != 0) {
      lock_ = queued_;
      queued_ = 0;
      sink_->OnLockGranted(lock_);
    }
    lock_ = 0;
    if (chromium_) FlushChromium(old);
    else FlushPlain();
    return S_OK;
  }
  STDMETHODIMP GetStatus(TS_STATUS* s) override {
    s->dwDynamicFlags = 0;
    s->dwStaticFlags = chromium_ ? TS_SS_TRANSITORY | TS_SS_NOHIDDENTEXT : TS_SS_NOHIDDENTEXT;
    return S_OK;
  }
  STDMETHODIMP QueryInsert(LONG a, LONG b, ULONG, LONG* ra, LONG* rb) override { *ra = a; *rb = b; return S_OK; }
  STDMETHODIMP GetSelection(ULONG, ULONG count, TS_SELECTION_ACP* s, ULONG* got) override {
    *got = 0;
    if (count == 0) return S_OK;
    s[0] = {sel_start, sel_end, {TS_AE_END, FALSE}};
    *got = 1;
    return S_OK;
  }
  STDMETHODIMP SetSelection(ULONG count, const TS_SELECTION_ACP* s) override {
    if (count > 0) { sel_start = s[0].acpStart; sel_end = s[0].acpEnd; }
    return S_OK;
  }
  STDMETHODIMP GetText(LONG a, LONG b, WCHAR* out, ULONG cap, ULONG* got, TS_RUNINFO* runs, ULONG run_cap,
                       ULONG* run_got, LONG* next) override {
    const LONG end = b < 0 ? static_cast<LONG>(buf_.size()) : b;
    if (a < 0 || a > end || end > static_cast<LONG>(buf_.size())) return TS_E_INVALIDPOS;
    ULONG n = static_cast<ULONG>(end - a);
    if (cap > 0) {
      n = std::min(n, cap);
      std::copy_n(buf_.data() + a, n, out);
    }
    *got = cap > 0 ? n : 0;
    *run_got = 0;
    if (run_cap > 0) { runs[0] = {n, TS_RT_PLAIN}; *run_got = 1; }
    *next = a + static_cast<LONG>(n);
    return S_OK;
  }
  STDMETHODIMP SetText(DWORD, LONG a, LONG b, const WCHAR* t, ULONG n, TS_TEXTCHANGE* c) override {
    sel_start = a;
    sel_end = b;
    LONG x = 0, y = 0;
    return InsertTextAtSelection(0, t, n, &x, &y, c);
  }
  STDMETHODIMP InsertTextAtSelection(DWORD flags, const WCHAR* t, ULONG n, LONG* a, LONG* b,
                                     TS_TEXTCHANGE* c) override {
    if (flags & TS_IAS_QUERYONLY) { *a = sel_start; *b = sel_end; return S_OK; }
    const LONG end = sel_start + static_cast<LONG>(n);
    inserted_ = true;
    rep_from_ = sel_start;
    rep_len_ = n;
    buf_.replace(sel_start, sel_end - sel_start, t, n);
    if (a) *a = sel_start;
    if (b) *b = end;
    if (c) *c = {sel_start, sel_end, end};
    sel_end = end;
    return S_OK;
  }
  STDMETHODIMP GetFormattedText(LONG, LONG, IDataObject**) override { return E_NOTIMPL; }
  STDMETHODIMP GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
  STDMETHODIMP QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* ok) override { *ok = FALSE; return S_OK; }
  STDMETHODIMP InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
  STDMETHODIMP InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*, TS_TEXTCHANGE*) override { return E_NOTIMPL; }
  STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG, const TS_ATTRID*) override { return S_OK; }
  STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
  STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override { return S_OK; }
  STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG*, BOOL*, LONG*) override { return E_NOTIMPL; }
  STDMETHODIMP RetrieveRequestedAttrs(ULONG, TS_ATTRVAL*, ULONG* n) override { *n = 0; return S_OK; }
  STDMETHODIMP GetEndACP(LONG* e) override { *e = static_cast<LONG>(buf_.size()); return S_OK; }
  STDMETHODIMP GetActiveView(TsViewCookie* v) override { *v = 1; return S_OK; }
  STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
  STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* r, BOOL* clip) override { *r = {}; *clip = FALSE; return S_OK; }
  STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override { *r = {}; return S_OK; }
  STDMETHODIMP GetWnd(TsViewCookie, HWND* w) override { *w = nullptr; return S_OK; }

  STDMETHODIMP OnStartComposition(ITfCompositionView*, BOOL* ok) override {
    *ok = !refuse_composition;
    started_ = !refuse_composition;
    return S_OK;
  }
  STDMETHODIMP OnUpdateComposition(ITfCompositionView*, ITfRange*) override { return S_OK; }
  STDMETHODIMP OnEndComposition(ITfCompositionView*) override { return S_OK; }

  STDMETHODIMP OnEndEdit(ITfContext* ctx, TfEditCookie, ITfEditRecord*) override {
    has_comp_ = false;
    ITfContextComposition* cc = nullptr;
    IEnumITfCompositionView* list = nullptr;
    if (FAILED(ctx->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&cc)))) return S_OK;
    if (SUCCEEDED(cc->EnumCompositions(&list)) && list) {
      ITfCompositionView* view = nullptr;
      if (list->Next(1, &view, nullptr) == S_OK && view) {
        ITfRange* r = nullptr;
        ITfRangeACP* acp = nullptr;
        if (SUCCEEDED(view->GetRange(&r)) && SUCCEEDED(r->QueryInterface(IID_ITfRangeACP, reinterpret_cast<void**>(&acp)))) {
          LONG a = 0, n = 0;
          acp->GetExtent(&a, &n);
          has_comp_ = n > 0;
          comp_from_ = a;
          comp_len_ = n;
          acp->Release();
        }
        if (r) r->Release();
        view->Release();
      }
      list->Release();
    }
    cc->Release();
    comp_start_ = has_comp_ ? comp_from_ : sel_start;
    return S_OK;
  }

 private:
  void Reload() {
    buf_ = page.text;
    sel_start = sel_end = static_cast<LONG>(page.caret);
  }
  void FlushChromium(size_t old) {
    if (!inserted_) {
      if (!page.composing && has_comp_ && started_) {  // 在已有文字上开始组字
        page.composing = true;
        page.from = comp_from_;
        page.to = comp_from_ + comp_len_;
      }
      return;  // 只改了选区：用输入法时不告诉页面
    }
    if (has_comp_) return;  // 组字中更新预编辑，这里的用例用不到
    if (!page.composing && old > static_cast<size_t>(rep_from_)) page.DeleteBefore(old - rep_from_);
    page.Insert(buf_.substr(page.composing ? old : rep_from_, rep_len_));
    Reload();
  }
  void FlushPlain() {
    page.text = buf_;
    page.caret = sel_end;
    page.composing = has_comp_;
  }

  const bool chromium_;
  ITextStoreACPSink* sink_ = nullptr;
  std::wstring buf_;
  DWORD lock_ = 0, queued_ = 0;
  bool started_ = false, inserted_ = false, has_comp_ = false;
  LONG rep_from_ = 0, comp_from_ = 0, comp_len_ = 0;
  ULONG rep_len_ = 0;
  size_t comp_start_ = 0;
};

struct Tsf {
  ITfThreadMgr* mgr = nullptr;
  TfClientId id = TF_CLIENTID_NULL;
};

ITfRange* RangeOf(ITfContext* ctx, TfEditCookie ec, LONG from, LONG to) {
  ITfRange* r = nullptr;
  LONG moved = 0;
  if (FAILED(ctx->GetStart(ec, &r))) return nullptr;
  r->ShiftEnd(ec, to, &moved, nullptr);
  r->ShiftStart(ec, from, &moved, nullptr);
  return r;
}

template <typename F>
void With(const Tsf& t, Host& host, F&& f) {
  ITfDocumentMgr* doc = nullptr;
  ITfContext* ctx = nullptr;
  TfEditCookie ec = 0;
  ITfSource* src = nullptr;
  DWORD cookie = 0;
  if (FAILED(t.mgr->CreateDocumentMgr(&doc)) ||
      FAILED(doc->CreateContext(t.id, 0, static_cast<ITextStoreACP*>(&host), &ctx, &ec)) || FAILED(doc->Push(ctx)) ||
      FAILED(ctx->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&src))) ||
      FAILED(src->AdviseSink(IID_ITfTextEditSink, static_cast<ITfTextEditSink*>(&host), &cookie))) {
    Expect(false, "建立 TSF 文档");
    return;
  }
  f(ctx);
  src->UnadviseSink(cookie);
  src->Release();
  doc->Pop(TF_POPF_ALL);
  ctx->Release();
  doc->Release();
}

// 旧做法：选中后写入。确认假宿主能复现用户报的现象
void OldWay(const Tsf& t, ITfContext* ctx, LONG from, LONG to, const std::wstring& word) {
  auto* s = new LambdaEditSession([&](TfEditCookie ec) {
    TF_SELECTION sel{};
    sel.range = RangeOf(ctx, ec, from, to);
    sel.style.ase = TF_AE_NONE;
    ctx->SetSelection(ec, 1, &sel);
    ITfInsertAtSelection* ins = nullptr;
    ctx->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&ins));
    ITfRange* done = nullptr;
    ins->InsertTextAtSelection(ec, 0, word.c_str(), static_cast<LONG>(word.size()), &done);
    if (done) done->Release();
    ins->Release();
    sel.range->Release();
  });
  HRESULT hr = E_FAIL;
  ctx->RequestEditSession(t.id, s, TF_ES_SYNC | TF_ES_READWRITE, &hr);
  s->Release();
}

struct Case { const wchar_t* text; size_t caret; LONG from, to; const wchar_t* word; const wchar_t* want; };

void Run(const Tsf& t) {
  {
    Host host(true, L"该爽完了", 2);
    With(t, host, [&](ITfContext* ctx) { OldWay(t, ctx, 2, 3, L"玩"); });
    Expect(host.page.text == L"该爽玩完了", "旧做法复现用户报的现象", host.page.text);
  }
  const Case cases[] = {
      {L"该爽完了", 2, 2, 3, L"玩", L"该爽玩了"},        // 原词在光标后（用户报的情形）
      {L"该爽完了", 3, 2, 3, L"玩", L"该爽玩了"},        // 在光标前
      {L"我们再见面吧", 3, 2, 4, L"在", L"我们在面吧"},  // 跨光标，长度变短
      {L"他的公式对", 1, 2, 4, L"攻势呢", L"他的攻势呢对"},  // 与光标不相邻，长度变长
      {L"完", 0, 0, 1, L"玩", L"玩"},
  };
  for (const bool chromium : {true, false}) {
    for (const Case& c : cases) {
      Host host(chromium, c.text, c.caret);
      const std::wstring original = std::wstring(c.text).substr(c.from, c.to - c.from);
      bool ok = false;
      With(t, host, [&](ITfContext* ctx) {
        ok = ReplaceExistingText(ctx, t.id, [&](TfEditCookie ec) { return RangeOf(ctx, ec, c.from, c.to); }, original, c.word);
      });
      Expect(ok && host.page.text == c.want, chromium ? "Chromium 式宿主替换" : "普通宿主替换", host.page.text);
      Expect(host.page.caret == c.from + wcslen(c.word) && !host.page.composing, "光标在新词后面，组字已结束");
    }
    // 不接受组字、文字对不上、放弃：都不能动原文
    for (const int why : {0, 1, 2}) {
      Host host(chromium, L"该爽完了", 2);
      host.refuse_composition = why == 0;
      bool ok = true;
      With(t, host, [&](ITfContext* ctx) {
        ok = ReplaceExistingText(ctx, t.id, [&](TfEditCookie ec) { return why == 2 ? nullptr : RangeOf(ctx, ec, 2, 3); },
                                 why == 1 ? L"晚" : L"完", L"玩");
      });
      Expect(!ok && host.page.text == L"该爽完了" && !host.page.composing, "换不了时原文不变", host.page.text);
    }
  }
}

}  // namespace

int main() {
  SetConsoleOutputCP(CP_UTF8);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  Tsf t;
  if (FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfThreadMgr,
                              reinterpret_cast<void**>(&t.mgr))) || FAILED(t.mgr->Activate(&t.id))) {
    std::printf("FAIL: 启动 TSF\n");
    return 1;
  }
  Run(t);
  t.mgr->Deactivate();
  t.mgr->Release();
  CoUninitialize();
  if (g_failures == 0) std::printf("All range replace tests passed.\n");
  return g_failures ? 1 : 0;
}
