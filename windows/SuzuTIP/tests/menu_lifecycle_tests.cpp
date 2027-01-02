#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_server.h>

#include "mode_button.h"
#include "mode_id.h"
#include "text_service.h"

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::tip;
using namespace suzu::win::transport;
using Microsoft::WRL::ComPtr;

int g_failures = 0;

void Check(bool ok, const char* what, int line) {
  if (!ok) {
    std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
    ++g_failures;
  }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

class FakeMenuServer {
 public:
  explicit FakeMenuServer(std::wstring pipe_name)
      : pipe_name_(std::move(pipe_name)) {
    auto prom = std::make_shared<std::promise<bool>>();
    auto fut = prom->get_future();
    auto signaled = std::make_shared<std::atomic<bool>>(false);
    thread_ = std::thread([this, prom, signaled]() {
      Run([prom, signaled]() {
        if (!signaled->exchange(true)) prom->set_value(true);
      });
      if (!signaled->exchange(true)) prom->set_value(false);
    });
    if (fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
      started_ok = fut.get();
    }
  }

  bool started_ok = false;

  ~FakeMenuServer() {
    server_.RequestStop();
    if (thread_.joinable()) thread_.join();
  }

  std::vector<std::string> TakeLog() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    out.swap(log_);
    return out;
  }

  void ResetAscii(bool ascii) { ascii_.store(ascii); }
  void SetFailExecBusyAfterApply(bool fail) {
    fail_exec_busy_after_apply_.store(fail);
  }
  void SetSupportMenuState(bool support) {
    support_menu_state_.store(support);
  }
  void SetProcessKeyTogglesAscii(bool toggle) {
    process_key_toggles_ascii_.store(toggle);
  }
  void SetReplyComposingOnAlpha(bool on) {
    reply_composing_on_alpha_.store(on);
  }

 private:
  void Log(const std::string& entry) {
    std::lock_guard<std::mutex> lock(mu_);
    log_.push_back(entry);
  }

  void Run(const std::function<void()>& on_ready) {
    server_.Run(
        pipe_name_,
        [this](PipeConnection& conn) {
          Frame f;
          while (conn.RecvFrame(f, 5000) == TransportStatus::kOk) {
            const auto type = static_cast<MessageType>(f.header.message_type);
            std::vector<uint8_t> out;
            if (type == MessageType::kHelloRequest) {
              Log("hello");
              HelloRequest h;
              DecodeHelloRequest(f.payload, h);
              uint64_t caps = kCapPing | kCapInputSession;
              if (support_menu_state_.load()) caps |= kCapInputMenuState;
              HelloResponse resp{kProtocolMajorV1, kProtocolMinorV1,
                                 h.capabilities & caps,
                                 "fake-menu"};
              EncodeHelloResponse(resp, out);
              conn.SendFrame(static_cast<uint16_t>(MessageType::kHelloResponse),
                             f.header.request_id, out, 1000);
            } else if (type == MessageType::kCreateSessionRequest) {
              Log("create");
              EncodeCreateSessionResponse(CreateSessionResponse{42}, out);
              conn.SendFrame(
                  static_cast<uint16_t>(MessageType::kCreateSessionResponse),
                  f.header.request_id, out, 1000);
            } else if (type == MessageType::kActivateSessionRequest) {
              Log("activate");
              ActivateSessionRequest req;
              DecodeActivateSessionRequest(f.payload, req);
              SnapshotResponse snap;
              snap.session_id = req.session_id;
              snap.focus_gen = req.focus_gen;
              snap.ascii_mode = ascii_.load();
              EncodeSnapshotResponse(snap, out);
              conn.SendFrame(
                  static_cast<uint16_t>(MessageType::kSnapshotResponse),
                  f.header.request_id, out, 1000);
            } else if (type == MessageType::kGetInputMenuStateRequest) {
              Log("state");
              InputMenuStateResponse resp;
              resp.has_session = true;
              resp.ascii_mode = ascii_.load();
              resp.ai_state = InputMenuAiState::kReady;
              resp.allowed_actions =
                  kMenuAllowInputOptions | kMenuAllowAiControl;
              EncodeInputMenuStateResponse(resp, out);
              conn.SendFrame(
                  static_cast<uint16_t>(MessageType::kInputMenuStateResponse),
                  f.header.request_id, out, 1000);
            } else if (type == MessageType::kExecuteInputMenuCommandRequest) {
              ExecuteInputMenuCommandRequest req;
              DecodeExecuteInputMenuCommandRequest(f.payload, req);
              Log("exec:" + std::to_string(static_cast<uint16_t>(req.command)));
              const bool next_ascii =
                  req.command == InputMenuCommand::kSetAsciiModeOn;
              ascii_.store(next_ascii);
              if (fail_exec_busy_after_apply_.load()) {
                EncodeErrorResponse({ErrorCode::kServerNotReady, "busy"}, out);
                conn.SendFrame(
                    static_cast<uint16_t>(MessageType::kErrorResponse),
                    f.header.request_id, out, 1000);
              } else {
                ExecuteInputMenuCommandResponse resp{
                    InputMenuExecStatus::kApplied, true, next_ascii, false};
                EncodeExecuteInputMenuCommandResponse(resp, out);
                conn.SendFrame(
                    static_cast<uint16_t>(
                        MessageType::kExecuteInputMenuCommandResponse),
                    f.header.request_id, out, 1000);
              }
            } else if (type == MessageType::kProcessKeyRequest) {
              Log("key");
              ProcessKeyRequest req;
              DecodeProcessKeyRequest(f.payload, req);
              SnapshotResponse snap;
              snap.session_id = req.session_id;
              snap.focus_gen = req.focus_gen;
              snap.key_seq = req.key_seq;
              snap.handled = false;
              if (reply_composing_on_alpha_.load() && req.keycode == 'a') {
                snap.handled = true;
                snap.composing = true;
                snap.ascii_mode = false;
              } else {
                const bool is_release = (req.modifiers & (1 << 30)) != 0;
                const bool is_switch_mod =
                    req.keycode == 0xFFE1 || req.keycode == 0xFFE3;
                if (process_key_toggles_ascii_.load() && is_release &&
                    is_switch_mod) {
                  ascii_.store(!ascii_.load());
                }
                snap.ascii_mode = ascii_.load();
              }
              EncodeSnapshotResponse(snap, out);
              conn.SendFrame(
                  static_cast<uint16_t>(MessageType::kSnapshotResponse),
                  f.header.request_id, out, 1000);
            } else if (type == MessageType::kCommandRequest) {
              Log("cmd");
              EncodeErrorResponse({ErrorCode::kUnknownMessageType, "unknown"},
                                  out);
              conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                             f.header.request_id, out, 1000);
            } else if (type == MessageType::kSetHostContextRequest) {
              Log("ctx");
              EncodeErrorResponse({ErrorCode::kUnknownMessageType, "unknown"},
                                  out);
              conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                             f.header.request_id, out, 1000);
            } else if (type == MessageType::kDestroySessionRequest) {
              Log("destroy");
              conn.SendFrame(
                  static_cast<uint16_t>(MessageType::kDestroySessionResponse),
                  f.header.request_id, {}, 1000);
            } else {
              Log("other:" + std::to_string(f.header.message_type));
              EncodeErrorResponse({ErrorCode::kUnknownMessageType, "unknown"},
                                  out);
              conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                             f.header.request_id, out, 1000);
            }
          }
        },
        on_ready);
  }

  std::wstring pipe_name_;
  PipeServer server_{8};
  std::atomic<bool> ascii_{false};
  std::atomic<bool> fail_exec_busy_after_apply_{false};
  std::atomic<bool> support_menu_state_{true};
  std::atomic<bool> process_key_toggles_ascii_{false};
  std::atomic<bool> reply_composing_on_alpha_{false};
  std::mutex mu_;
  std::vector<std::string> log_;
  std::thread thread_;
};

class FakeContextView final : public ITfContextView {
 public:
  explicit FakeContextView(HWND hwnd) : hwnd_(hwnd) {}
  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid == IID_IUnknown || iid == __uuidof(ITfContextView)) {
      *out = static_cast<ITfContextView*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG r = --refs_;
    if (r == 0) delete this;
    return r;
  }
  STDMETHODIMP GetRangeFromPoint(TfEditCookie, const POINT*, DWORD,
                                 ITfRange**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetTextExt(TfEditCookie, ITfRange*, RECT*, BOOL*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetScreenExt(RECT*) override { return E_NOTIMPL; }
  STDMETHODIMP GetWnd(HWND* phwnd) override {
    if (!phwnd) return E_POINTER;
    *phwnd = hwnd_;
    return S_OK;
  }

  bool reject_sync = false;

 private:
  LONG refs_ = 1;
  HWND hwnd_;
};

class FakeContext final : public ITfContext, public ITfSource {
 public:
  explicit FakeContext(HWND hwnd) : view_(new FakeContextView(hwnd)) {}
  ~FakeContext() { view_->Release(); }

  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid == IID_IUnknown || iid == __uuidof(ITfContext)) {
      *out = static_cast<ITfContext*>(this);
    } else if (iid == __uuidof(ITfSource)) {
      *out = static_cast<ITfSource*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG r = --refs_;
    if (r == 0) delete this;
    return r;
  }
  STDMETHODIMP RequestEditSession(TfClientId, ITfEditSession* session,
                                  DWORD flags, HRESULT* hr_session) override {
    if (!session || !hr_session) return E_INVALIDARG;
    if (reject_sync && (flags & TF_ES_SYNC)) {
      *hr_session = TF_E_SYNCHRONOUS;
      return TF_E_SYNCHRONOUS;
    }
    if (flags & TF_ES_SYNC) {
      *hr_session = session->DoEditSession(1);
      return S_OK;
    }
    *hr_session = S_OK;
    return S_OK;
  }
  STDMETHODIMP InWriteSession(TfClientId, BOOL* out) override {
    if (out) *out = FALSE;
    return S_OK;
  }
  STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG, TF_SELECTION*,
                            ULONG* fetched) override {
    if (fetched) *fetched = 0;
    return S_OK;
  }
  STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetStart(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
  STDMETHODIMP GetEnd(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
  STDMETHODIMP GetActiveView(ITfContextView** out) override {
    if (!out) return E_POINTER;
    *out = view_;
    view_->AddRef();
    return S_OK;
  }
  STDMETHODIMP EnumViews(IEnumTfContextViews**) override { return E_NOTIMPL; }
  STDMETHODIMP GetStatus(TF_STATUS*) override { return E_NOTIMPL; }
  STDMETHODIMP GetProperty(REFGUID, ITfProperty**) override { return E_NOTIMPL; }
  STDMETHODIMP GetAppProperty(REFGUID, ITfReadOnlyProperty**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP TrackProperties(const GUID**, ULONG, const GUID**, ULONG,
                               ITfReadOnlyProperty**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP EnumProperties(IEnumTfProperties**) override { return E_NOTIMPL; }
  STDMETHODIMP GetDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
  STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange*,
                                 ITfRangeBackup**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP AdviseSink(REFIID, IUnknown*, DWORD* cookie) override {
    if (!cookie) return E_POINTER;
    *cookie = ++next_cookie_;
    return S_OK;
  }
  STDMETHODIMP UnadviseSink(DWORD) override { return S_OK; }

  bool reject_sync = false;

 private:
  LONG refs_ = 1;
  DWORD next_cookie_ = 10;
  FakeContextView* view_;
};

class FakeDocMgr final : public ITfDocumentMgr {
 public:
  explicit FakeDocMgr(ITfContext* ctx) : ctx_(ctx) { ctx_->AddRef(); }
  ~FakeDocMgr() { ctx_->Release(); }

  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid == IID_IUnknown || iid == __uuidof(ITfDocumentMgr)) {
      *out = static_cast<ITfDocumentMgr*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG r = --refs_;
    if (r == 0) delete this;
    return r;
  }
  STDMETHODIMP CreateContext(TfClientId, DWORD, IUnknown*, ITfContext**,
                             TfEditCookie*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP Push(ITfContext*) override { return E_NOTIMPL; }
  STDMETHODIMP Pop(DWORD) override { return E_NOTIMPL; }
  void SetTopContext(ITfContext* next) {
    if (next) next->AddRef();
    if (ctx_) ctx_->Release();
    ctx_ = next;
  }

  STDMETHODIMP GetTop(ITfContext** out) override {
    if (!out) return E_POINTER;
    *out = ctx_;
    ctx_->AddRef();
    return S_OK;
  }
  STDMETHODIMP GetBase(ITfContext** out) override { return GetTop(out); }
  STDMETHODIMP EnumContexts(IEnumTfContexts**) override { return E_NOTIMPL; }

  bool reject_sync = false;

 private:
  LONG refs_ = 1;
  ITfContext* ctx_;
};

class FakeThreadMgr final : public ITfThreadMgr,
                            public ITfSource,
                            public ITfLangBarItemMgr {
 public:
  explicit FakeThreadMgr(ITfDocumentMgr* doc) : doc_(doc) {
    if (doc_) doc_->AddRef();
  }
  ~FakeThreadMgr() {
    if (item_) item_->Release();
    if (doc_) doc_->Release();
  }

  ComPtr<ITfLangBarItemButton> GetButton() const {
    ComPtr<ITfLangBarItemButton> btn;
    if (item_) item_->QueryInterface(IID_PPV_ARGS(&btn));
    return btn;
  }

  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid == IID_IUnknown || iid == __uuidof(ITfThreadMgr)) {
      *out = static_cast<ITfThreadMgr*>(this);
    } else if (iid == __uuidof(ITfSource)) {
      *out = static_cast<ITfSource*>(this);
    } else if (iid == __uuidof(ITfLangBarItemMgr)) {
      *out = static_cast<ITfLangBarItemMgr*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG r = --refs_;
    if (r == 0) delete this;
    return r;
  }
  STDMETHODIMP Activate(TfClientId* id) override {
    if (id) *id = 1;
    return S_OK;
  }
  STDMETHODIMP Deactivate() override { return S_OK; }
  STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
  STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetFocus(ITfDocumentMgr** out) override {
    if (!out) return E_POINTER;
    if (!doc_) {
      *out = nullptr;
      return S_OK;
    }
    *out = doc_;
    doc_->AddRef();
    return S_OK;
  }
  STDMETHODIMP SetFocus(ITfDocumentMgr*) override { return E_NOTIMPL; }
  STDMETHODIMP AssociateFocus(HWND, ITfDocumentMgr*, ITfDocumentMgr**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP IsThreadFocus(BOOL* focus) override {
    if (focus) *focus = TRUE;
    return S_OK;
  }
  STDMETHODIMP GetFunctionProvider(REFCLSID, ITfFunctionProvider**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr**) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP AdviseSink(REFIID, IUnknown*, DWORD* cookie) override {
    if (!cookie) return E_POINTER;
    *cookie = ++next_cookie_;
    return S_OK;
  }
  STDMETHODIMP UnadviseSink(DWORD) override { return S_OK; }

  STDMETHODIMP EnumItems(IEnumTfLangBarItems**) override { return E_NOTIMPL; }
  STDMETHODIMP GetItem(REFGUID, ITfLangBarItem** out) override {
    if (!out) return E_POINTER;
    if (!item_) return E_FAIL;
    *out = item_;
    item_->AddRef();
    return S_OK;
  }
  STDMETHODIMP AddItem(ITfLangBarItem* item) override {
    if (item_) item_->Release();
    item_ = item;
    if (item_) item_->AddRef();
    return S_OK;
  }
  STDMETHODIMP RemoveItem(ITfLangBarItem* item) override {
    if (item_ == item && item_) {
      item_->Release();
      item_ = nullptr;
    }
    return S_OK;
  }
  STDMETHODIMP AdviseItemSink(ITfLangBarItemSink*, DWORD*, REFGUID) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnadviseItemSink(DWORD) override { return E_NOTIMPL; }
  STDMETHODIMP GetItemFloatingRect(DWORD, REFGUID, RECT*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetItemsStatus(ULONG, const GUID*, DWORD*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetItemNum(ULONG* c) override {
    if (c) *c = item_ ? 1 : 0;
    return S_OK;
  }
  STDMETHODIMP GetItems(ULONG, ITfLangBarItem**, TF_LANGBARITEMINFO*, DWORD*,
                        ULONG* fetched) override {
    if (fetched) *fetched = 0;
    return E_NOTIMPL;
  }
  STDMETHODIMP AdviseItemsSink(ULONG, ITfLangBarItemSink**, const GUID*,
                               DWORD*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnadviseItemsSink(ULONG, DWORD*) override { return E_NOTIMPL; }

  bool reject_sync = false;

 private:
  LONG refs_ = 1;
  DWORD next_cookie_ = 1;
  ITfDocumentMgr* doc_;
  ITfLangBarItem* item_ = nullptr;
};

std::function<void()> g_timer_cb;
bool g_host_override_cursor = false;
int g_host_setcursor_count = 0;

LRESULT CALLBACK OwnerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_SETCURSOR && g_host_override_cursor) {
    ++g_host_setcursor_count;
    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZENS)));
    return TRUE;
  }
  if (msg == WM_TIMER && wp == 1) {
    KillTimer(hwnd, 1);
    if (g_timer_cb) {
      auto cb = std::move(g_timer_cb);
      g_timer_cb = nullptr;
      cb();
    }
    return 0;
  }
  if (msg == WM_TIMER && wp == 2) {
    KillTimer(hwnd, 2);
    EndMenu();
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateOwnerWindow() {
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &OwnerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"SuzuMenuLifecycleTestWnd";
    RegisterClassExW(&wc);
    registered = true;
  }
  return CreateWindowExW(0, L"SuzuMenuLifecycleTestWnd", L"", WS_POPUP, 0, 0,
                         100, 100, nullptr, nullptr, GetModuleHandleW(nullptr),
                         nullptr);
}

std::wstring GetButtonText(ITfLangBarItemButton* btn) {
  BSTR b = nullptr;
  if (FAILED(btn->GetText(&b)) || !b) return {};
  std::wstring out(b);
  SysFreeString(b);
  return out;
}

HWND FindThreadPopupMenu() {
  HWND candidate = nullptr;
  const DWORD this_tid = GetCurrentThreadId();
  while ((candidate = FindWindowExW(nullptr, candidate, L"#32768", nullptr)) !=
         nullptr) {
    if (GetWindowThreadProcessId(candidate, nullptr) == this_tid) {
      return candidate;
    }
  }
  return nullptr;
}

}  // namespace

int main() {
  CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
  HWND owner = CreateOwnerWindow();
  CHECK(owner != nullptr);

  const std::wstring pipe = L"\\\\.\\pipe\\Suzu.MenuLifecycleTest." +
                            std::to_wstring(GetCurrentProcessId());
  FakeMenuServer server(pipe);
  CHECK(server.started_ok);

  ComPtr<FakeContext> ctx;
  ctx.Attach(new FakeContext(owner));
  ComPtr<FakeContext> ctx2;
  ctx2.Attach(new FakeContext(owner));
  ComPtr<FakeDocMgr> doc;
  doc.Attach(new FakeDocMgr(ctx.Get()));

  const POINT pt{200, 200};
  const RECT area{190, 190, 210, 210};

  // Case 1: Unknown security state (no focus read yet) refuses menu & sends zero IPC.
  {
    ComPtr<FakeThreadMgr> empty_tm;
    empty_tm.Attach(new FakeThreadMgr(nullptr));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(empty_tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = empty_tm->GetButton();
    CHECK(btn != nullptr);
    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_FALSE);
    CHECK(btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area) == S_FALSE);
    CHECK(server.TakeLog().empty());
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 1b: RequestEditSession returns TF_E_SYNCHRONOUS -> both left and right click refuse.
  {
    ctx->reject_sync = true;
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr);
    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_FALSE);
    CHECK(btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area) == S_FALSE);
    CHECK(server.TakeLog().empty());
    CHECK(SUCCEEDED(svc->Deactivate()));
    ctx->reject_sync = false;
  }

  // Case 2: Modal loop blocks CanSwitch() and re-entrancy; Deactivate() cancels via EndMenu().
  {
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && svc->CanSwitch());

    bool timer_ran = false;
    bool can_switch_in_menu = true;
    HRESULT reentry_hr = S_OK;
    g_timer_cb = [&]() {
      timer_ran = true;
      can_switch_in_menu = svc->CanSwitch();
      reentry_hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
      svc->Deactivate();
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(timer_ran);
    CHECK(!can_switch_in_menu);
    CHECK(reentry_hr == S_FALSE);
    CHECK(hr == S_OK || hr == S_FALSE);
    CHECK(svc->CanSwitch());
    const auto log = server.TakeLog();
    CHECK(!log.empty() && log.front() == "state");
    CHECK(std::find_if(log.begin(), log.end(), [](const std::string& e) {
            return e.rfind("exec:", 0) == 0;
          }) == log.end());
  }

  // Case 3: OnSetFocus(FALSE) mid-menu cancels via EndMenu() without executing a command.
  {
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr);

    bool timer_ran = false;
    g_timer_cb = [&]() {
      timer_ran = true;
      svc->OnSetFocus(FALSE);
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(timer_ran);
    CHECK(hr == S_OK || hr == S_FALSE);
    CHECK(svc->CanSwitch());
    const auto log = server.TakeLog();
    CHECK(!log.empty() && log.front() == "state");
    CHECK(std::find_if(log.begin(), log.end(), [](const std::string& e) {
            return e.rfind("exec:", 0) == 0;
          }) == log.end());
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 4: Selecting first menu item executes kSetAsciiModeOn and updates ModeButton immediately.
  {
    server.ResetAscii(false);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    bool timer_ran = false;
    bool found_popup = false;
    bool posted_keys = false;
    g_timer_cb = [&]() {
      timer_ran = true;
      HWND popup = FindThreadPopupMenu();
      found_popup = (popup != nullptr);
      if (popup) {
        posted_keys = PostMessageW(popup, WM_KEYDOWN, VK_DOWN, 0) &&
                      PostMessageW(popup, WM_KEYUP, VK_DOWN, 0) &&
                      PostMessageW(popup, WM_KEYDOWN, VK_RETURN, 0) &&
                      PostMessageW(popup, WM_KEYUP, VK_RETURN, 0);
      } else {
        EndMenu();
      }
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(timer_ran && found_popup && posted_keys);
    CHECK(hr == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(server.TakeLog() == (std::vector<std::string>{"state", "exec:1"}));
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 5: Top ITfContext swap while popup menu is open discards selected command.
  {
    server.ResetAscii(false);
    doc->SetTopContext(ctx.Get());
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr);

    bool timer_ran = false;
    bool found_popup = false;
    g_timer_cb = [&]() {
      timer_ran = true;
      doc->SetTopContext(ctx2.Get());
      HWND popup = FindThreadPopupMenu();
      found_popup = (popup != nullptr);
      if (popup) {
        CHECK(PostMessageW(popup, WM_KEYDOWN, VK_DOWN, 0));
        CHECK(PostMessageW(popup, WM_KEYUP, VK_DOWN, 0));
        CHECK(PostMessageW(popup, WM_KEYDOWN, VK_RETURN, 0));
        CHECK(PostMessageW(popup, WM_KEYUP, VK_RETURN, 0));
      } else {
        EndMenu();
      }
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(timer_ran && found_popup);
    CHECK(hr == S_FALSE);
    CHECK(server.TakeLog() == std::vector<std::string>{"state"});
    doc->SetTopContext(ctx.Get());
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 6: Server restart + right-click first recovers session and syncs ModeButton.
  {
    const std::wstring restart_pipe = pipe + L".restart";
    auto srv1 = std::make_unique<FakeMenuServer>(restart_pipe);
    CHECK(srv1->started_ok);
    srv1->ResetAscii(false);

    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(restart_pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    // Simulate server restart with opposite mode (English).
    srv1.reset();
    auto srv2 = std::make_unique<FakeMenuServer>(restart_pipe);
    CHECK(srv2->started_ok);
    srv2->ResetAscii(true);

    g_timer_cb = []() { EndMenu(); };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(hr == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    const auto log = srv2->TakeLog();
    CHECK(std::find(log.begin(), log.end(), "hello") != log.end());
    CHECK(std::find(log.begin(), log.end(), "create") != log.end());
    CHECK(std::find(log.begin(), log.end(), "activate") != log.end());
    CHECK(!log.empty() && log.back() == "state");
    CHECK(std::find_if(log.begin(), log.end(), [](const std::string& e) {
            return e.rfind("exec:", 0) == 0;
          }) == log.end());
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 7: In-flight command applies on server yet returns kServerNotReady ->
  // next key resyncs authoritative mode without retrying the command.
  {
    server.ResetAscii(false);
    server.SetFailExecBusyAfterApply(true);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    bool timer_ran = false;
    bool found_popup = false;
    bool posted_keys = false;
    g_timer_cb = [&]() {
      timer_ran = true;
      HWND popup = FindThreadPopupMenu();
      found_popup = (popup != nullptr);
      if (popup) {
        posted_keys = PostMessageW(popup, WM_KEYDOWN, VK_DOWN, 0) &&
                      PostMessageW(popup, WM_KEYUP, VK_DOWN, 0) &&
                      PostMessageW(popup, WM_KEYDOWN, VK_RETURN, 0) &&
                      PostMessageW(popup, WM_KEYUP, VK_RETURN, 0);
      } else {
        EndMenu();
      }
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    CHECK(timer_ran && found_popup && posted_keys);
    CHECK(hr == S_FALSE);
    CHECK(GetButtonText(btn.Get()) == L"中");
    CHECK(server.TakeLog() == (std::vector<std::string>{"state", "exec:1"}));

    server.SetFailExecBusyAfterApply(false);
    BOOL eaten = TRUE;
    CHECK(SUCCEEDED(svc->OnTestKeyDown(ctx.Get(), 'A', 0, &eaten)));
    CHECK(eaten == FALSE);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(server.TakeLog() == std::vector<std::string>{"state"});
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 8: Left-click toggles 中 -> 英 -> 中 via input menu state/commands,
  // returning S_OK without sending kProcessKeyRequest (works with custom chord /
  // F-key / Shift_L disabled).
  {
    server.ResetAscii(false);
    server.SetFailExecBusyAfterApply(false);
    server.SetSupportMenuState(true);
    server.SetProcessKeyTogglesAscii(false);
    server.SetReplyComposingOnAlpha(false);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(server.TakeLog() == (std::vector<std::string>{"state", "exec:1"}));

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"中");
    CHECK(server.TakeLog() == (std::vector<std::string>{"state", "exec:2"}));
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 9: Left-click in-flight error after server applies -> returns S_FALSE,
  // does not retry, next key resyncs ModeButton via state.
  {
    server.ResetAscii(false);
    server.SetFailExecBusyAfterApply(true);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_FALSE);
    CHECK(GetButtonText(btn.Get()) == L"中");
    CHECK(server.TakeLog() == (std::vector<std::string>{"state", "exec:1"}));

    server.SetFailExecBusyAfterApply(false);
    BOOL eaten = TRUE;
    CHECK(SUCCEEDED(svc->OnTestKeyDown(ctx.Get(), 'A', 0, &eaten)));
    CHECK(eaten == FALSE);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(server.TakeLog() == std::vector<std::string>{"state"});
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 10: Legacy server without kCapInputMenuState falls back to modifier
  // tap; returns S_OK when mode actually toggles even with handled=false, and
  // returns S_FALSE when mode does not change.
  {
    const std::wstring legacy_pipe = pipe + L".legacy";
    FakeMenuServer legacy_srv(legacy_pipe);
    CHECK(legacy_srv.started_ok);
    legacy_srv.ResetAscii(false);
    legacy_srv.SetSupportMenuState(false);
    legacy_srv.SetProcessKeyTogglesAscii(true);

    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(legacy_pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)legacy_srv.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(legacy_srv.TakeLog() == (std::vector<std::string>{"key", "key"}));

    legacy_srv.SetProcessKeyTogglesAscii(false);
    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_FALSE);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(legacy_srv.TakeLog() == (std::vector<std::string>{"key", "key"}));
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 11: TF_TMAE_SECUREMODE falls back to modifier tap for left-click
  // (S_OK when mode switches even with handled=false); right-click stays disabled.
  {
    server.ResetAscii(false);
    server.SetSupportMenuState(true);
    server.SetProcessKeyTogglesAscii(true);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, TF_TMAE_SECUREMODE)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    CHECK(btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area) == S_FALSE);
    CHECK(server.TakeLog().empty());

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    CHECK(server.TakeLog() == (std::vector<std::string>{"key", "key"}));
    server.SetProcessKeyTogglesAscii(false);
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 12: Active composition avoids SetSessionOption and falls back to
  // modifier tap so uncommitted preedit isn't silently discarded.
  {
    server.ResetAscii(false);
    server.SetSupportMenuState(true);
    server.SetReplyComposingOnAlpha(true);
    server.SetProcessKeyTogglesAscii(true);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr && GetButtonText(btn.Get()) == L"中");

    BOOL eaten = FALSE;
    const LPARAM a_lparam = (static_cast<LPARAM>(MapVirtualKeyW('A', MAPVK_VK_TO_VSC)) << 16) | 1;
    CHECK(SUCCEEDED(svc->OnKeyDown(ctx.Get(), 'A', a_lparam, &eaten)));
    CHECK(eaten == TRUE);
    CHECK(server.TakeLog() == std::vector<std::string>{"key"});

    CHECK(btn->OnClick(TF_LBI_CLK_LEFT, pt, &area) == S_OK);
    CHECK(GetButtonText(btn.Get()) == L"英");
    const auto log = server.TakeLog();
    CHECK(log == (std::vector<std::string>{"key", "key"}));
    server.SetReplyComposingOnAlpha(false);
    server.SetProcessKeyTogglesAscii(false);
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  // Case 13: Popup owner isolates host WM_SETCURSOR, preserves IDC_ARROW,
  // does not steal focus, and destroys helper HWND after exit.
  {
    server.ResetAscii(false);
    server.SetSupportMenuState(true);
    server.SetFailExecBusyAfterApply(false);
    ComPtr<FakeThreadMgr> tm;
    tm.Attach(new FakeThreadMgr(doc.Get()));
    ComPtr<TextService> svc;
    svc.Attach(new TextService(pipe));
    CHECK(SUCCEEDED(svc->ActivateEx(tm.Get(), 1, 0)));
    (void)server.TakeLog();
    auto btn = tm->GetButton();
    CHECK(btn != nullptr);

    g_host_override_cursor = true;
    g_host_setcursor_count = 0;
    const HWND focus_before = GetFocus();
    HWND menu_owner = nullptr;
    bool timer_ran = false;
    bool found_popup = false;
    g_timer_cb = [&]() {
      timer_ran = true;
      HWND popup = FindThreadPopupMenu();
      found_popup = (popup != nullptr);
      if (popup) {
        GUITHREADINFO gti{};
        gti.cbSize = sizeof(gti);
        CHECK(GetGUIThreadInfo(GetCurrentThreadId(), &gti) != FALSE);
        menu_owner = gti.hwndMenuOwner;
        CHECK(menu_owner != nullptr && menu_owner != owner);
        wchar_t cls[64]{};
        if (menu_owner) {
          GetClassNameW(menu_owner, cls, static_cast<int>(std::size(cls)));
        }
        CHECK(std::wcscmp(cls, L"SuzuTipPopupMenuOwner") == 0);
        SendMessageW(popup, WM_SETCURSOR, reinterpret_cast<WPARAM>(popup),
                     MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        SendMessageW(popup, WM_SETCURSOR, reinterpret_cast<WPARAM>(popup),
                     MAKELPARAM(HTBORDER, WM_MOUSEMOVE));
        CHECK(g_host_setcursor_count == 0);
        CHECK(GetCursor() ==
              LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)));
        CHECK(GetFocus() == focus_before);
      }
      EndMenu();
    };
    CHECK(SetTimer(owner, 1, 40, nullptr) != 0);
    CHECK(SetTimer(owner, 2, 1000, nullptr) != 0);
    const HRESULT hr = btn->OnClick(TF_LBI_CLK_RIGHT, pt, &area);
    KillTimer(owner, 2);
    g_host_override_cursor = false;
    CHECK(timer_ran && found_popup);
    CHECK(hr == S_OK);
    CHECK(menu_owner != nullptr && !IsWindow(menu_owner));
    CHECK(SUCCEEDED(svc->Deactivate()));
  }

  DestroyWindow(owner);
  CoUninitialize();
  if (g_failures > 0) {
    std::fprintf(stderr, "%d menu lifecycle test failure(s)\n", g_failures);
    return 1;
  }
  std::printf("All suzu_win_tip_menu_lifecycle_tests passed.\n");
  return 0;
}
