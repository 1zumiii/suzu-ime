// 换内核测试：真实的外壳、内核、TSF 和服务，宿主是下面的假文本框，它可以扣住编辑锁，逼写入排队。
//
//   win_core_switch_test run   <工作目录> <SuzuTIP.dll> <SuzuTipCore.dll> <假内核目录> <服务 1 的 pid> <管道 1> <管道 2>
//   win_core_switch_test first <外壳目录> <期望的内核末位字母，没有内核时为 ->
//   win_core_switch_test cost  <外壳目录>
//
// run 在工作目录里摆出外壳目录，内核按 SuzuTipCore-00000000000<字母>.dll 命名（外壳不核对哈希）。
// 只在本进程里换用指定的 DLL，不动系统注册；要求本机装着 Suzu（系统才会激活它）。内核打开默认管道的调用改接到测试服务。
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
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "guids.h"

namespace fs = std::filesystem;
using suzu::win::tip::kClsidSuzuTextService;

namespace {

std::atomic<int> g_failures{0};
std::string U8(const std::wstring& s) {
  char b[2048]{};
  WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, b, sizeof(b) - 1, nullptr, nullptr);
  return b;
}
bool Check(bool ok, const char* what, const std::wstring& got = L"") {
  if (!ok) g_failures++;
  std::printf("  %s %s%s%s\n", ok ? "通过" : "失败", what, got.empty() ? "" : "：", U8(got).substr(0, 200).c_str());
  return ok;
}

// ---- 改接管道，并记下最近连接服务的是哪个内核 ----

std::wstring g_pipe;
thread_local wchar_t t_core = L'-';  // 本线程最近连上输入管道的内核，文件名末位字母

std::wstring Redirect(LPCWSTR name) {
  const std::wstring s = name != nullptr ? name : L"";
  if (s.find(L"\\pipe\\Suzu.Input.") == std::wstring::npos) return s;
  const size_t r = s.find(L".Render");
  return g_pipe + (r == std::wstring::npos ? L"" : s.substr(r));
}
HANDLE WINAPI MyCreateFile(LPCWSTR n, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) {
  const std::wstring to = Redirect(n);
  const HANDLE h = CreateFileW(to.c_str(), a, sh, sa, d, f, t);
  if (h != INVALID_HANDLE_VALUE && to == g_pipe) {
    HMODULE m = nullptr;
    wchar_t path[1024]{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(_ReturnAddress()), &m);
    const DWORD len = GetModuleFileNameW(m, path, 1024);
    if (len > 5) t_core = path[len - 5];
  }
  return h;
}
BOOL WINAPI MyWaitPipe(LPCWSTR n, DWORD t) { return WaitNamedPipeW(Redirect(n).c_str(), t); }

int Patch(HMODULE m, const char* name, void* to) {
  auto* b = reinterpret_cast<BYTE*>(m);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + reinterpret_cast<IMAGE_DOS_HEADER*>(b)->e_lfanew);
  auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
      b + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
  int n = 0;
  for (; d->Name != 0; d++) {
    auto* o = reinterpret_cast<IMAGE_THUNK_DATA*>(b + d->OriginalFirstThunk);
    auto* t = reinterpret_cast<IMAGE_THUNK_DATA*>(b + d->FirstThunk);
    for (; o->u1.AddressOfData != 0; o++, t++) {
      if (IMAGE_SNAP_BY_ORDINAL(o->u1.Ordinal)) continue;
      if (strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + o->u1.AddressOfData)->Name, name) != 0) continue;
      DWORD p;
      VirtualProtect(t, sizeof(*t), PAGE_READWRITE, &p);
      t->u1.Function = reinterpret_cast<ULONG_PTR>(to);
      VirtualProtect(t, sizeof(*t), p, &p);
      n++;
    }
  }
  return n;
}

// ---- 假文本框 ----

class Store final : public ITextStoreACP, public ITfContextOwnerCompositionSink {
 public:
  std::wstring text;
  LONG sel_start = 0, sel_end = 0;
  bool hold = false;  // 扣住编辑锁：同步请求一律拒绝，异步请求排队
  int starts = 0;     // 开始过几次组字

  // 放开编辑锁，执行排队的编辑。
  void Unhold() {
    hold = false;
    while (queued_ != 0) {
      const DWORD f = std::exchange(queued_, 0);
      Grant(f);
    }
  }
  bool queued() const { return queued_ != 0; }
  // 软件自己输入一个字符。
  void Type(wchar_t c) {
    const LONG a = sel_start, b = sel_end;
    text.replace(a, b - a, 1, c);
    sel_start = sel_end = a + 1;
    if (sink_ == nullptr) return;
    const TS_TEXTCHANGE ch{a, b, a + 1};
    sink_->OnTextChange(0, &ch);
    sink_->OnSelectionChange();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** p) override {
    *p = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITextStoreACP) *p = static_cast<ITextStoreACP*>(this);
    else if (riid == IID_ITfContextOwnerCompositionSink) *p = static_cast<ITfContextOwnerCompositionSink*>(this);
    return *p != nullptr ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }  // 由测试持有
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP AdviseSink(REFIID, IUnknown* u, DWORD) override {
    UnadviseSink(nullptr);
    return u->QueryInterface(IID_ITextStoreACPSink, reinterpret_cast<void**>(&sink_));
  }
  STDMETHODIMP UnadviseSink(IUnknown*) override {
    if (sink_ != nullptr) std::exchange(sink_, nullptr)->Release();
    return S_OK;
  }
  STDMETHODIMP RequestLock(DWORD f, HRESULT* r) override {
    if (hold || lock_ != 0) {
      if ((f & TS_LF_SYNC) != 0) {
        *r = TS_E_SYNCHRONOUS;
        return S_OK;
      }
      queued_ |= f & TS_LF_READWRITE;
      *r = TS_S_ASYNC;
      return S_OK;
    }
    *r = Grant(f & TS_LF_READWRITE);
    if (!hold) Unhold();
    return S_OK;
  }
  STDMETHODIMP GetStatus(TS_STATUS* s) override { *s = {0, TS_SS_NOHIDDENTEXT}; return S_OK; }
  STDMETHODIMP QueryInsert(LONG a, LONG b, ULONG, LONG* ra, LONG* rb) override { *ra = a; *rb = b; return S_OK; }
  STDMETHODIMP GetSelection(ULONG, ULONG n, TS_SELECTION_ACP* s, ULONG* got) override {
    *got = n > 0 ? 1 : 0;
    if (n > 0) s[0] = {sel_start, sel_end, {TS_AE_END, FALSE}};
    return S_OK;
  }
  STDMETHODIMP SetSelection(ULONG n, const TS_SELECTION_ACP* s) override {
    if (n > 0) { sel_start = s[0].acpStart; sel_end = s[0].acpEnd; }
    return S_OK;
  }
  STDMETHODIMP GetText(LONG a, LONG b, WCHAR* out, ULONG cap, ULONG* got, TS_RUNINFO* runs, ULONG run_cap,
                       ULONG* run_got, LONG* next) override {
    const LONG end = b < 0 ? static_cast<LONG>(text.size()) : b;
    if (a < 0 || a > end || end > static_cast<LONG>(text.size())) return TS_E_INVALIDPOS;
    ULONG n = static_cast<ULONG>(end - a);
    if (cap > 0) { n = std::min(n, cap); std::copy_n(text.data() + a, n, out); }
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
  STDMETHODIMP InsertTextAtSelection(DWORD f, const WCHAR* t, ULONG n, LONG* a, LONG* b, TS_TEXTCHANGE* c) override {
    if ((f & TS_IAS_QUERYONLY) != 0) { *a = sel_start; *b = sel_end; return S_OK; }
    const LONG end = sel_start + static_cast<LONG>(n);
    text.replace(sel_start, sel_end - sel_start, t != nullptr ? t : L"", n);
    if (a != nullptr) *a = sel_start;
    if (b != nullptr) *b = end;
    if (c != nullptr) *c = {sel_start, sel_end, end};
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
  STDMETHODIMP GetEndACP(LONG* e) override { *e = static_cast<LONG>(text.size()); return S_OK; }
  STDMETHODIMP GetActiveView(TsViewCookie* v) override { *v = 1; return S_OK; }
  STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override { return E_NOTIMPL; }
  STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* r, BOOL* c) override { *r = {-3000, -3000, -2990, -2980}; *c = FALSE; return S_OK; }
  STDMETHODIMP GetScreenExt(TsViewCookie, RECT* r) override { *r = {-3000, -3000, -2600, -2900}; return S_OK; }
  STDMETHODIMP GetWnd(TsViewCookie, HWND* w) override { *w = nullptr; return S_OK; }
  STDMETHODIMP OnStartComposition(ITfCompositionView*, BOOL* ok) override { *ok = TRUE; starts++; return S_OK; }
  STDMETHODIMP OnUpdateComposition(ITfCompositionView*, ITfRange*) override { return S_OK; }
  STDMETHODIMP OnEndComposition(ITfCompositionView*) override { return S_OK; }

 private:
  HRESULT Grant(DWORD f) {
    lock_ = f;
    const HRESULT hr = sink_ != nullptr ? sink_->OnLockGranted(f) : E_UNEXPECTED;
    lock_ = 0;
    return hr;
  }
  ITextStoreACPSink* sink_ = nullptr;
  DWORD lock_ = 0, queued_ = 0;
};

// ---- 宿主线程：两个文本框，一个由系统创建并激活的外壳对象 ----
//
// 激活和按键登记是真的，但按键与焦点通知由测试直接交给外壳：系统只通知前台线程，测试窗口不能抢用户的
// 前台。系统转发这一段靠真实软件验收。

struct Box {
  Store store;
  ITfDocumentMgr* doc = nullptr;
  ITfContext* ctx = nullptr;
};

void Pump(DWORD ms) {
  const ULONGLONG end = GetTickCount64() + ms;
  MSG m;
  do {
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    if (ms > 0) Sleep(1);
  } while (GetTickCount64() < end);
}

// 系统创建输入法时先看本进程登记的 COM 类，再看注册表。登记这个工厂，系统就会创建被测的外壳，
// 而不是本机装着的 Suzu；激活、客户端编号和按键登记都走系统的正式流程。
class Factory final : public IClassFactory {
 public:
  IClassFactory* real = nullptr;
  ITfTextInputProcessorEx* made = nullptr;
  STDMETHODIMP QueryInterface(REFIID riid, void** p) override {
    *p = riid == IID_IUnknown || riid == IID_IClassFactory ? static_cast<IClassFactory*>(this) : nullptr;
    return *p != nullptr ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** p) override {
    const HRESULT hr = real->CreateInstance(outer, riid, p);
    if (SUCCEEDED(hr) && made == nullptr) {
      static_cast<IUnknown*>(*p)->QueryInterface(IID_ITfTextInputProcessorEx, reinterpret_cast<void**>(&made));
    }
    return hr;
  }
  STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};

class HostThread {
 public:
  bool Start(HMODULE shell) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // 软件的主窗口，不显示。线程没有别的顶层窗口时，候选框一销毁系统就停用输入法（见用例 11）。
    main = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    const auto get = reinterpret_cast<HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**)>(
        reinterpret_cast<void*>(GetProcAddress(shell, "DllGetClassObject")));
    TfClientId app = 0;
    if (get == nullptr ||
        FAILED(get(kClsidSuzuTextService, IID_IClassFactory, reinterpret_cast<void**>(&factory.real))) ||
        FAILED(CoRegisterClassObject(kClsidSuzuTextService, &factory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &reg)) ||
        FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfThreadMgr,
                                reinterpret_cast<void**>(&tm))) ||
        FAILED(tm->Activate(&app)) || FAILED(tm->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&ks)))) {
      return false;
    }
    for (Box& b : box) {
      TfEditCookie ec = 0;
      if (FAILED(tm->CreateDocumentMgr(&b.doc)) ||
          FAILED(b.doc->CreateContext(app, 0, static_cast<ITextStoreACP*>(&b.store), &b.ctx, &ec)) ||
          FAILED(b.doc->Push(b.ctx))) {
        return false;
      }
    }
    tm->SetFocus(box[0].doc);
    Pump(50);
    if (factory.made == nullptr) {
      // 当前输入法不是 Suzu：只在本线程切过去
      ITfInputProcessorProfileMgr* profiles = nullptr;
      if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                     IID_ITfInputProcessorProfileMgr, reinterpret_cast<void**>(&profiles)))) {
        profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, 0x0804, kClsidSuzuTextService,
                                  suzu::win::tip::kGuidSuzuProfile, nullptr, TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
        profiles->Release();
        Pump(200);
      }
    }
    tip = factory.made;
    if (tip == nullptr) {
      std::printf("系统没有激活 Suzu：本机要先装好并启用 Suzu 才能跑这个测试，跳过\n");
      return false;
    }
    tip->QueryInterface(IID_ITfKeyEventSink, reinterpret_cast<void**>(&keys));
    ITfClientId* ids = nullptr;
    tm->QueryInterface(IID_ITfClientId, reinterpret_cast<void**>(&ids));
    ids->GetClientId(kClsidSuzuTextService, &tid);
    ids->Release();
    return true;
  }
  bool Activate() {
    const bool ok = SUCCEEDED(tip->ActivateEx(tm, tid, 0));
    Pump(20);
    return ok;
  }
  void Stop() {
    for (Box& b : box) { b.doc->Pop(TF_POPF_ALL); b.ctx->Release(); b.doc->Release(); }
    ks->Release();
    tm->Deactivate();  // 系统会停用外壳
    tm->Release();
    if (keys != nullptr) keys->Release();
    if (tip != nullptr) tip->Release();
    CoRevokeClassObject(reg);
    if (main != nullptr) DestroyWindow(main);
    if (factory.real != nullptr) factory.real->Release();
  }
  // 按一个键。输入法不处理的字符由软件自己输入。
  void Key(WPARAM vk, wchar_t ch = 0) {
    const LPARAM down = 1 | (static_cast<LPARAM>(MapVirtualKeyW(static_cast<UINT>(vk), 0)) << 16);
    const LPARAM up = down | static_cast<LPARAM>(0xC0000000);
    BOOL eat = FALSE, done = FALSE;
    ITfContext* const c = box[at].ctx;
    keys->OnTestKeyDown(c, vk, down, &eat);
    if (eat) { keys->OnKeyDown(c, vk, down, &done); eaten++; }
    if (!eat || !done) {
      if (ch != 0) box[at].store.Type(ch);
    }
    eat = FALSE;
    keys->OnTestKeyUp(c, vk, up, &eat);
    if (eat) keys->OnKeyUp(c, vk, up, &eat);
  }
  void Word(const char* pinyin) {
    for (const char* p = pinyin; *p != 0; ++p) Key(static_cast<WPARAM>(*p - 'a' + 'A'), static_cast<wchar_t>(*p));
  }
  void Space() { Key(VK_SPACE, L' '); }
  // 切到另一个文本框再切回来。
  void Refocus(DWORD ms = 15) {
    tm->SetFocus(box[1 - at].doc);
    tm->SetFocus(box[at].doc);
    ITfThreadMgrEventSink* focus = nullptr;
    tip->QueryInterface(IID_ITfThreadMgrEventSink, reinterpret_cast<void**>(&focus));
    focus->OnSetFocus(box[at].doc, box[1 - at].doc);
    focus->Release();
    Pump(ms);
  }
  bool Composing() {
    ITfContextComposition* cc = nullptr;
    IEnumITfCompositionView* list = nullptr;
    ITfCompositionView* v = nullptr;
    box[at].ctx->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&cc));
    cc->EnumCompositions(&list);
    const bool any = list != nullptr && list->Next(1, &v, nullptr) == S_OK && v != nullptr;
    if (v != nullptr) v->Release();
    if (list != nullptr) list->Release();
    cc->Release();
    return any;
  }
  Store& store() { return box[at].store; }

  ITfThreadMgr* tm = nullptr;
  ITfKeystrokeMgr* ks = nullptr;
  ITfTextInputProcessorEx* tip = nullptr;
  TfClientId tid = 0;
  Factory factory;
  DWORD reg = 0;
  HWND main = nullptr;
  Box box[2];
  ITfKeyEventSink* keys = nullptr;
  int at = 0, eaten = 0;
};

bool CandidateVisible() {
  bool seen = false;
  EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM p) -> BOOL {
    if (IsWindowVisible(h) && (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_LAYERED) != 0) *reinterpret_cast<bool*>(p) = true;
    return TRUE;
  }, reinterpret_cast<LPARAM>(&seen));
  return seen;
}

// ---- 外壳目录 ----

fs::path g_dir;
std::wstring CoreName(wchar_t id) { return std::wstring(L"SuzuTipCore-00000000000") + id + L".dll"; }
void Point(wchar_t current, wchar_t previous, bool hot) {
  const fs::path tmp = g_dir / L"current.txt.new", to = g_dir / L"current.txt";
  {
    std::ofstream f(tmp, std::ios::binary);
    f << "current=" << fs::path(CoreName(current)).string() << "\r\nprevious=" << fs::path(CoreName(previous)).string()
      << "\r\nhot_switch=" << (hot ? 1 : 0) << "\r\n";
  }
  // 与安装程序相同：改名替换。软件可能正好在读，重试几次。
  for (int i = 0; i < 50 && !MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING); ++i) Sleep(2);
}
bool Hook(wchar_t id) {
  const HMODULE m = LoadLibraryW((g_dir / CoreName(id)).c_str());
  return m != nullptr && Patch(m, "CreateFileW", reinterpret_cast<void*>(&MyCreateFile)) > 0 &&
         Patch(m, "WaitNamedPipeW", reinterpret_cast<void*>(&MyWaitPipe)) > 0;
}

int RunSelf(const std::wstring& args) {
  wchar_t exe[1024]{};
  GetModuleFileNameW(nullptr, exe, 1024);
  std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args;
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  std::fflush(stdout);
  if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return -1;
  DWORD code = 99;
  if (WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
  else TerminateProcess(pi.hProcess, 98);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return static_cast<int>(code);
}

wchar_t LoadedCore() {
  for (const wchar_t id : {L'a', L'b', L'c', L'd', L'e', L'f'}) {
    if (GetModuleHandleW((g_dir / CoreName(id)).c_str()) != nullptr) return id;
  }
  return L'-';
}

int First(const wchar_t* want) {
  HostThread h;
  const bool started = h.Start(LoadLibraryW((g_dir / L"SuzuTIP.dll").c_str()));
  if (want[0] == L'-') {  // 没有可用的内核：按键原样交给软件
    if (started) h.Word("a");
    return started && h.eaten == 0 && h.store().text == L"a" ? 0 : 1;
  }
  const wchar_t got = LoadedCore();
  h.Stop();
  return started && got == want[0] ? 0 : 1;
}

int Cost() {
  HostThread h;
  if (!h.Start(LoadLibraryW((g_dir / L"SuzuTIP.dll").c_str()))) return 1;
  ITfKeyEventSink* const k = h.keys;
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  constexpr int kCalls = 1000000;
  BOOL eat = FALSE;
  QueryPerformanceCounter(&a);
  for (int i = 0; i < kCalls; ++i) k->OnTestKeyDown(h.box[0].ctx, 'A', 1, &eat);
  QueryPerformanceCounter(&b);
  h.Stop();
  std::printf("  外壳转发一次按键 %.1f 纳秒\n", double(b.QuadPart - a.QuadPart) * 1e9 / double(f.QuadPart) / kCalls);
  return 0;
}

int Run(int argc, wchar_t** argv) {
  if (argc < 9) return 87;
  g_dir = fs::path(argv[2]) / L"tip";
  fs::remove_all(g_dir);
  fs::create_directories(g_dir);
  fs::copy_file(argv[3], g_dir / L"SuzuTIP.dll");
  const fs::path fakes = argv[5];
  for (const wchar_t id : {L'a', L'b', L'c'}) {
    fs::copy_file(argv[4], g_dir / CoreName(id));
    std::ofstream(g_dir / CoreName(id), std::ios::binary | std::ios::app) << static_cast<char>(id);
  }
  std::ofstream(g_dir / CoreName(L'd'), std::ios::binary) << "not a dll";
  fs::copy_file(fakes / L"fake_core_abi.dll", g_dir / CoreName(L'e'));
  fs::copy_file(fakes / L"fake_core_fail.dll", g_dir / CoreName(L'f'));
  const HANDLE server = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, _wtoi(argv[6]));
  g_pipe = argv[7];
  for (const wchar_t id : {L'a', L'b', L'c'}) if (!Hook(id)) return std::printf("无法改接内核的管道\n"), 2;
  Point(L'a', L'b', true);

  const HMODULE shell = LoadLibraryW((g_dir / L"SuzuTIP.dll").c_str());
  HostThread h;
  if (!h.Start(shell)) return h.tip == nullptr ? 77 : 2;
  h.Word("nihao");
  h.Space();
  const std::wstring word = h.store().text;
  std::printf("[1] 来回切换\n");
  Check(h.eaten == 6 && t_core == L'a', "系统激活外壳，第一个内核收到按键");
  if (!Check(word.size() == 2 && word[0] > 0x4E00, "打字上屏", word)) return 1;

  // 1. 来回切换，每次打一个词
  auto usage = [] {
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    return std::vector<DWORD>{handles, GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS),
                              GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)};
  };
  constexpr int kRounds = 200;
  std::vector<DWORD> before;
  std::wstring want = word;
  int missed = 0;
  double worst = 0, total = 0;
  LARGE_INTEGER freq, t0, t1;
  QueryPerformanceFrequency(&freq);
  for (int i = 0; i < kRounds; ++i) {
    const wchar_t id = i % 2 == 0 ? L'b' : L'a';
    Point(id, id == L'a' ? L'b' : L'a', true);
    QueryPerformanceCounter(&t0);
    h.Refocus(0);
    QueryPerformanceCounter(&t1);
    const double ms = double(t1.QuadPart - t0.QuadPart) * 1000 / double(freq.QuadPart);
    worst = std::max(worst, ms);
    total += ms;
    if (t_core != id) missed++;
    h.Word("nihao");
    h.Space();
    want += word;
    Pump(5);
    if (i == 19) before = usage();
  }
  const std::vector<DWORD> after = usage();
  CLSID fg{};
  h.ks->GetForeground(&fg);
  std::printf("  切换耗时平均 %.1f 毫秒，最长 %.1f 毫秒；句柄 %lu→%lu，窗口 %lu→%lu，GDI %lu→%lu\n", total / kRounds, worst,
              before[0], after[0], before[1], after[1], before[2], after[2]);
  Check(missed == 0, "200 次都换上了指定的内核");
  Check(h.store().text == want, "200 次切换后文字不丢、不重");
  Check(after[0] <= before[0] + 10 && after[1] <= before[1] + 2 && after[2] <= before[2] + 2, "句柄和窗口不增长");
  Check(IsEqualCLSID(fg, kClsidSuzuTextService) != FALSE, "按键登记始终有效");
  auto clear = [&] { h.store().text.clear(); h.store().sel_start = h.store().sel_end = 0; };
  clear();
  Point(L'a', L'b', true);
  h.Refocus();

  std::printf("[2] 打拼音时有新内核\n");
  h.Word("ni");
  Point(L'b', L'a', true);
  ITfKeyEventSink* const keys = h.keys;
  keys->OnSetFocus(TRUE);  // 只触发检查，不结束组字
  Pump(20);
  Check(t_core == L'a' && h.Composing(), "组字中不切换");
  h.Word("hao");
  h.Space();
  Pump(20);
  Check(h.store().text == word, "这个词照常上屏", h.store().text);
  Check(t_core == L'b', "打完后松开按键就换上");
  clear();

  std::printf("[3] 写入还在排队时有新内核\n");
  h.Word("nihao");
  h.store().hold = true;
  h.Space();
  Point(L'a', L'b', true);
  keys->OnSetFocus(TRUE);
  Pump(700);  // 等候选框的计时器都过去，只剩编辑会话挡着
  Check(h.store().queued() && h.store().text != word, "上屏的写入在排队");
  Check(t_core == L'b', "推迟切换");
  h.store().Unhold();
  Check(h.store().text == word, "放开后文字写入", h.store().text);
  keys->OnSetFocus(TRUE);
  Pump(20);
  Check(t_core == L'a', "随后换上");
  h.Word("nihao");
  h.Space();
  Check(h.store().text == word + word, "不丢、不重、不错位", h.store().text);
  clear();

  std::printf("[4] 写入还在排队时停用输入法\n");
  h.Word("nihao");
  h.store().hold = true;
  h.Space();
  Pump(20);
  int starts = h.store().starts;
  h.tip->Deactivate();
  h.store().Unhold();
  Pump(20);
  Check(h.store().text == word, "已上屏的字照常写入", h.store().text);
  Check(!h.Composing() && h.store().starts == starts && !CandidateVisible(), "没有新的组字和候选框");
  clear();
  Check(h.Activate(), "重新激活");
  h.Word("n");
  h.store().hold = true;
  h.Word("i");
  Pump(20);
  starts = h.store().starts;
  h.tip->Deactivate();
  h.store().Unhold();
  Pump(20);
  Check(h.store().text.empty() && !h.Composing() && h.store().starts == starts && !CandidateVisible(),
        "没上屏的拼音清掉，不留残字", h.store().text);
  clear();
  h.Activate();

  std::printf("[5] 英文状态下切换\n");
  Point(L'b', L'a', true);
  BYTE state[256]{};
  auto shift = [&] {
    GetKeyboardState(state);
    state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
    SetKeyboardState(state);
    BOOL e = FALSE;
    const LPARAM lp = 1 | (0x2A << 16);
    keys->OnTestKeyDown(h.box[0].ctx, VK_SHIFT, lp, &e);
    if (e) keys->OnKeyDown(h.box[0].ctx, VK_SHIFT, lp, &e);
    state[VK_SHIFT] = state[VK_LSHIFT] = 0;
    SetKeyboardState(state);
    keys->OnTestKeyUp(h.box[0].ctx, VK_SHIFT, lp | static_cast<LPARAM>(0xC0000000), &e);
    if (e) keys->OnKeyUp(h.box[0].ctx, VK_SHIFT, lp | static_cast<LPARAM>(0xC0000000), &e);
  };
  Pump(400);
  shift();
  Pump(1500);  // 中英提示消失
  h.Refocus();
  h.Word("hi");
  Check(t_core == L'b' && h.store().text == L"hi", "换上后仍是英文", h.store().text);
  Pump(400);
  shift();
  Pump(1500);
  clear();

  std::printf("[6] 换不上的内核\n");
  const struct { wchar_t id; const char* what; } bad[] = {
      {L'd', "损坏的文件"}, {L'e', "接口版本不对"}, {L'f', "激活失败"}, {L'9', "文件不存在"}};
  for (const auto& b : bad) {
    Point(b.id, L'b', true);
    h.Refocus();
    h.Refocus();
    h.Word("nihao");
    h.Space();
    Check(t_core == L'b' && h.store().text == word, b.what, h.store().text);
    clear();
  }
  // 失败过的文件换回好的版本也不再试；下一个新版照常换
  Point(L'c', L'b', true);
  h.Refocus();
  Check(t_core == L'c', "下一个新版照常换上");

  std::printf("[7] 一直不失去焦点\n");
  Pump(5200);
  Point(L'a', L'c', true);
  h.Word("nihao");
  Check(t_core == L'c', "组字中发现新内核，不切换");
  h.Space();
  Pump(20);
  Check(t_core == L'a' && h.store().text == word, "空闲后换上", h.store().text);
  clear();

  std::printf("[8] 关掉热切换\n");
  Point(L'b', L'a', false);
  h.Refocus();
  h.Word("nihao");
  h.Space();
  Check(t_core == L'a' && h.store().text == word, "已打开的软件不换");
  h.tip->Deactivate();
  h.Activate();
  h.Refocus();
  Check(t_core == L'a', "重新激活也不换");
  clear();
  std::wstring first = L"first \"" + g_dir.wstring() + L"\" ";
  Check(RunSelf(first + L"b") == 0, "新打开的软件用新内核");
  Point(L'd', L'c', true);
  Check(RunSelf(first + L"c") == 0, "首次启动时当前版坏了，用上一版");
  Point(L'd', L'e', true);
  Check(RunSelf(first + L"-") == 0, "两版都坏了，仍能激活，按键交给软件");

  std::printf("[9] 切换时服务重启\n");
  Point(L'b', L'a', true);
  TerminateProcess(server, 1);
  WaitForSingleObject(server, 3000);
  g_pipe = argv[8];
  h.Refocus();
  Pump(600);
  h.Word("nihao");
  h.Space();
  Check(t_core == L'b' && h.store().text == word, "换上后接着打字", h.store().text);
  clear();

  std::printf("[10] 两个线程同时切换\n");
  std::atomic<int> round{0}, ready{0}, wrong{0};
  std::atomic<bool> stop{false};
  auto body = [&](HostThread& t) {
    std::wstring expect;
    int seen = 0;
    while (!stop) {
      if (round == seen) { Pump(1); continue; }
      seen = round;
      t.Refocus(1);
      if (t_core != (seen % 2 != 0 ? L'a' : L'b')) wrong++;
      t.Word("nihao");
      t.Space();
      expect += word;
      if (t.store().text != expect) wrong++;
      Pump(5);
      ready++;
    }
  };
  std::thread other([&] {
    HostThread t;
    if (!t.Start(shell)) { wrong += 1000; ready = 1 << 20; return; }
    ready++;
    body(t);
    t.Stop();
    CoUninitialize();
  });
  while (ready == 0) Pump(1);
  std::thread driver([&] {
    for (int i = 1; i <= 40; ++i) {
      ready = 0;
      Point(i % 2 != 0 ? L'a' : L'b', L'c', true);
      round = i;
      for (int w = 0; ready < 2 && w < 5000; ++w) Sleep(1);
    }
    stop = true;
  });
  body(h);
  driver.join();
  other.join();
  Check(wrong == 0, "各切换 40 次，文字都对");

  std::printf("[11] 切换途中系统停用输入法\n");
  DestroyWindow(std::exchange(h.main, nullptr));
  h.Word("ni");
  h.Key(VK_ESCAPE);
  Pump(20);
  Point(t_core == L'a' ? L'b' : L'a', L'c', true);
  keys->OnSetFocus(TRUE);  // 候选框是最后一个窗口：旧内核一停用，系统就停用外壳
  Pump(50);
  clear();
  h.tip->Deactivate();
  Check(h.Activate(), "不崩溃，还能重新激活");
  h.Word("nihao");
  h.Space();
  Check(h.store().text == word, "接着打字", h.store().text);
  h.Stop();
  return g_failures == 0 ? 0 : 1;
}

}  // namespace

// 崩溃时说明落在哪个模块，再退出。
LONG CALLBACK OnCrash(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT) return EXCEPTION_CONTINUE_SEARCH;
  void* frames[24]{};
  const USHORT n = RtlCaptureStackBackTrace(0, 24, frames, nullptr);
  std::printf("访问冲突，地址 %p\n", e->ExceptionRecord->ExceptionAddress);
  for (USHORT i = 0; i < n; ++i) {
    HMODULE m = nullptr;
    wchar_t path[1024] = L"?";
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(frames[i]), &m);
    if (m != nullptr) GetModuleFileNameW(m, path, 1024);
    std::printf("  %s+0x%llx\n", U8(fs::path(path).filename().wstring()).c_str(),
                static_cast<unsigned long long>(static_cast<BYTE*>(frames[i]) - reinterpret_cast<BYTE*>(m)));
  }
  std::fflush(stdout);
  ExitProcess(5);
}

int wmain(int argc, wchar_t** argv) {
  AddVectoredExceptionHandler(1, OnCrash);
  setvbuf(stdout, nullptr, _IONBF, 0);
  SetConsoleOutputCP(CP_UTF8);
  const std::wstring mode = argc > 1 ? argv[1] : L"";
  if (mode == L"run") {
    // 看门狗：卡住时不留在后台
    std::thread([] { Sleep(110000); std::puts("超时退出"); ExitProcess(9); }).detach();
    const int rc = Run(argc, argv);
    if (rc == 77) ExitProcess(77);
    std::printf(rc == 0 ? "换内核测试通过\n" : "换内核测试失败 %d 项\n", g_failures.load());
    std::fflush(stdout);
    ExitProcess(static_cast<UINT>(rc));
  }
  if (argc < 3) return 87;
  g_dir = argv[2];
  if (mode == L"first" && argc > 3) return First(argv[3]);
  if (mode == L"cost") return Cost();
  return 87;
}
