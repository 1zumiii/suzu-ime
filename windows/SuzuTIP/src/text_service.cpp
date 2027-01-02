#include "text_service.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>

#include <inputscope.h>

#include <suzu/win/menu/input_menu.h>
#include <suzu/win/transport/pipe_endpoint.h>

#include "cursor_swap.h"
#include "diag_log.h"
#include "input_watch.h"
#include "edit_session.h"
#include "preedit_caret.h"
#include "key_translator.h"
#include "range_replace.h"

namespace suzu::win::tip {

namespace {

// Read-only edit session used by ITfTextLayoutSink::OnLayoutChange to
// reposition the candidate window once hosts like Chromium finish async layout.
class RepositionEditSession final : public ITfEditSession {
 public:
  RepositionEditSession(TextService* owner,
                        ITfContext* context,
                        ITfContextView* view)
      : owner_(owner), context_(context), view_(view) {
    owner_->AddRef();
    context_->AddRef();
    if (view_) view_->AddRef();
  }
  ~RepositionEditSession() {
    if (view_) view_->Release();
    context_->Release();
    owner_->Release();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
      *ppv = static_cast<ITfEditSession*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override {
    return ref_.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (n == 0) delete this;
    return n;
  }
  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    try {
      owner_->RepositionInEditSession(ec, context_, view_);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  std::atomic<ULONG> ref_{1};
  EditSessionToken token_;
  TextService* owner_;
  ITfContext* context_;
  ITfContextView* view_;
};

// Read-only edit session to read up to kContextReadChars UTF-16 code units before the cursor.
class ReadContextEditSession final : public ITfEditSession {
 public:
  ReadContextEditSession(TextService* owner,
                         ITfContext* context,
                         std::string& out_utf8,
                         bool& out_secure)
      : owner_(owner),
        context_(context),
        out_utf8_(out_utf8),
        out_secure_(out_secure) {
    owner_->AddRef();
    context_->AddRef();
  }

  ~ReadContextEditSession() {
    context_->Release();
    owner_->Release();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfEditSession)) {
      *ppv = static_cast<ITfEditSession*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  STDMETHODIMP_(ULONG) Release() override {
    const ULONG rem = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (rem == 0) delete this;
    return rem;
  }

  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    try {
      owner_->ReadContextBeforeCursorInEditSession(ec, context_, out_utf8_,
                                                   out_secure_);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  std::atomic<ULONG> ref_count_{1};
  EditSessionToken token_;
  TextService* owner_;
  ITfContext* context_;
  std::string& out_utf8_;
  bool& out_secure_;
};

// SUZU_CMD_CLEAR_COMPOSITION and SUZU_CONTEXT_TSF in suzu_core.h. The TIP
// does not include the core header (it must not depend on the core).
constexpr int32_t kCmdClearComposition = 7;
// 晚到或处理超过这么久，手停下来后去要补排的候选。
constexpr int32_t kSlowKeyMs = 40;
constexpr UINT kRefreshPollMs = 50;
constexpr ULONGLONG kRefreshGiveUpMs = 800;  // 核心最晚在停手 250 ms 后通知，再加模型的时间
constexpr int32_t kContextSourceTsf = 3;
// SUZU_HOST_EDIT_* in suzu_core.h：宿主里发生的、核心看不到的编辑。
constexpr int32_t kHostEditBackspace = 1;
constexpr int32_t kHostEditDelete = 2;
constexpr int32_t kHostEditOther = 3;
constexpr int32_t kHostEditWord = 4;
constexpr int32_t kXkCapsLock = 0xFFE5;

// 点按一次 Caps Lock，还原系统的大写状态。
void InjectCapsLockTap() noexcept {
  INPUT inputs[2] = {};
  inputs[0].type = INPUT_KEYBOARD;
  inputs[0].ki.wVk = VK_CAPITAL;
  inputs[1].type = INPUT_KEYBOARD;
  inputs[1].ki.wVk = VK_CAPITAL;
  inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
  ::SendInput(2, inputs, sizeof(INPUT));
}

// 光标换词：主键盘区数字 1～9 对应的候选下标；不是（或带修饰键）返回 -1。
int SwapDigitIndex(const KeyStateInput& ks) noexcept {
  if (ks.ctrl || ks.alt || ks.shift) return -1;
  if (ks.vk >= '1' && ks.vk <= '9') return static_cast<int>(ks.vk - '1');
  return -1;
}

// InputScope.h declares GUID_PROP_INPUTSCOPE with DEFINE_GUID but no import
// library defines it; keep a local copy (same value as the SDK header).
constexpr GUID kGuidPropInputScope = {
    0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};

uint32_t ScanCodeOf(LPARAM lparam) noexcept {
  return static_cast<uint32_t>((static_cast<ULONG_PTR>(lparam) >> 16) & 0xFF);
}

// True if a VT_I4 compartment on the context is set (e.g. the host disabled
// the keyboard for this field).
bool ReadContextCompartmentFlag(ITfContext* context, REFGUID guid) noexcept {
  ITfCompartmentMgr* mgr = nullptr;
  if (FAILED(context->QueryInterface(IID_ITfCompartmentMgr,
                                     reinterpret_cast<void**>(&mgr))) ||
      mgr == nullptr) {
    return false;
  }
  bool set = false;
  ITfCompartment* comp = nullptr;
  if (SUCCEEDED(mgr->GetCompartment(guid, &comp)) && comp != nullptr) {
    VARIANT v{};  // VT_EMPTY; VariantInit would need oleaut32
    if (SUCCEEDED(comp->GetValue(&v)) && v.vt == VT_I4) {
      set = v.lVal != 0;
    }
    comp->Release();
  }
  mgr->Release();
  return set;
}

// True if the range's InputScope marks a password field. TS_SS_NOHIDDENTEXT
// is NOT a password signal; the input scope is.
bool RangeHasPasswordInputScope(TfEditCookie ec,
                                ITfContext* context,
                                ITfRange* range) noexcept {
  ITfProperty* prop = nullptr;
  if (FAILED(context->GetProperty(kGuidPropInputScope, &prop)) ||
      prop == nullptr) {
    return false;
  }
  bool password = false;
  VARIANT v{};  // VT_EMPTY
  if (SUCCEEDED(prop->GetValue(ec, range, &v)) && v.vt == VT_UNKNOWN &&
      v.punkVal != nullptr) {
    ITfInputScope* scope = nullptr;
    if (SUCCEEDED(v.punkVal->QueryInterface(
            __uuidof(ITfInputScope), reinterpret_cast<void**>(&scope))) &&
        scope != nullptr) {
      InputScope* scopes = nullptr;
      UINT count = 0;
      if (SUCCEEDED(scope->GetInputScopes(&scopes, &count)) &&
          scopes != nullptr) {
        for (UINT i = 0; i < count; ++i) {
          if (scopes[i] == IS_PASSWORD || scopes[i] == IS_NUMERIC_PASSWORD) {
            password = true;
          }
        }
        CoTaskMemFree(scopes);
      }
      scope->Release();
    }
  }
  // VariantClear would need oleaut32; the only owned value is the IUnknown.
  if (v.vt == VT_UNKNOWN && v.punkVal != nullptr) {
    v.punkVal->Release();
  }
  prop->Release();
  return password;
}

#ifdef SUZU_TIP_DIAG
// ---- 诊断日志（只在 SUZU_TIP_DIAG 构建里有）。只记键的类别与修饰键状态，不记字母、数字等具体按键。
const char* DiagKeyClass(WPARAM vk) noexcept {
  switch (vk) {
    case VK_SHIFT: return "Shift";
    case VK_LSHIFT: return "LShift";
    case VK_RSHIFT: return "RShift";
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return "Ctrl";
    case VK_MENU: case VK_LMENU: case VK_RMENU: return "Alt";
    case VK_LWIN: case VK_RWIN: return "Win";
    case VK_CAPITAL: return "Caps";
    case VK_PROCESSKEY: return "ProcessKey";
    case VK_PACKET: return "Packet";
    case VK_SPACE: return "Space";
    case VK_RETURN: return "Enter";
    case VK_BACK: return "Back";
    case VK_ESCAPE: return "Esc";
    default: break;
  }
  if (vk >= 'A' && vk <= 'Z') return "letter";
  if (vk >= '0' && vk <= '9') return "digit";
  if (vk >= VK_LEFT && vk <= VK_DOWN) return "arrow";
  if (vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT) return "nav";
  return "other";
}

bool DiagIsModifierVk(WPARAM vk) noexcept {
  switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: case VK_CONTROL: case VK_LCONTROL:
    case VK_RCONTROL: case VK_MENU: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN:
      return true;
    default:
      return false;
  }
}

// th= 本线程的键盘状态（GetKeyState，TIP 判定用的就是它），as= 物理状态（GetAsyncKeyState）。
void DiagMods(char* out, size_t n) noexcept {
  auto th = [](int vk) { return (GetKeyState(vk) & 0x8000) ? 1 : 0; };
  auto as = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) ? 1 : 0; };
  std::snprintf(out, n, "th=S%dC%dA%dW%d as=S%dC%dA%dW%d", th(VK_SHIFT), th(VK_CONTROL), th(VK_MENU),
                th(VK_LWIN) | th(VK_RWIN), as(VK_SHIFT), as(VK_CONTROL), as(VK_MENU),
                as(VK_LWIN) | as(VK_RWIN));
}

const char* DiagDisabledReason(ITfContext* context) noexcept {
  if (context == nullptr) return "null_ctx";
  if (ReadContextCompartmentFlag(context, GUID_COMPARTMENT_KEYBOARD_DISABLED)) return "kb_disabled";
  if (ReadContextCompartmentFlag(context, GUID_COMPARTMENT_EMPTYCONTEXT)) return "empty_ctx";
  return "?";
}

// 线程级 TSF 状态区（-1 表示读不到）。Suzu 自己不写这些，记下来看宿主或系统有没有改。
long DiagThreadCompartment(ITfThreadMgr* tm, REFGUID guid) noexcept {
  if (tm == nullptr) return -1;
  ITfCompartmentMgr* mgr = nullptr;
  if (FAILED(tm->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&mgr))) || mgr == nullptr) {
    return -1;
  }
  long result = -1;
  ITfCompartment* comp = nullptr;
  if (SUCCEEDED(mgr->GetCompartment(guid, &comp)) && comp != nullptr) {
    VARIANT v;
    VariantInit(&v);
    if (SUCCEEDED(comp->GetValue(&v)) && v.vt == VT_I4) result = v.lVal;
    VariantClear(&v);
    comp->Release();
  }
  mgr->Release();
  return result;
}

// 一次按键回调的记录：析构时写一行，含回调名、键类别、lParam 标志位、修饰键、消息时间、
// 提前返回的位置、是否吞键和单按 Shift 的判定状态。
struct DiagKeyTrace {
  const char* cb;
  WPARAM wparam;
  LPARAM lparam;
  BOOL* eaten;
  const KeyFlow* kf;
  const char** gate;
  DWORD msg_time;
  DiagKeyTrace(const char* c, WPARAM w, LPARAM l, BOOL* e, const KeyFlow* k, const char** g) noexcept
      : cb(c), wparam(w), lparam(l), eaten(e), kf(k), gate(g), msg_time(static_cast<DWORD>(GetMessageTime())) {
    *gate = "pass";
  }
  ~DiagKeyTrace() {
    char mods[64];
    DiagMods(mods, sizeof(mods));
    const unsigned scan = DiagIsModifierVk(wparam) ? static_cast<unsigned>((lparam >> 16) & 0xFF) : 0;
    SUZU_DIAG("key %-11s %-6s vk=0x%02X scan=0x%02X rep=%u ext=%u prev=%u up=%u %s msgtime=%lu gate=%s eaten=%d sdown=0x%X chord=%d",
              cb, DiagKeyClass(wparam), DiagIsModifierVk(wparam) ? static_cast<unsigned>(wparam) : 0u, scan,
              static_cast<unsigned>(lparam & 0xFFFF), static_cast<unsigned>((lparam >> 24) & 1),
              static_cast<unsigned>((lparam >> 30) & 1), static_cast<unsigned>((lparam >> 31) & 1), mods,
              static_cast<unsigned long>(msg_time), *gate, (eaten && *eaten) ? 1 : 0, kf->shift_down_vk(),
              kf->shift_chord() ? 1 : 0);
  }
};
#define SUZU_KEY_TRACE(name) DiagKeyTrace diag_key_trace_(name, wparam, lparam, eaten, &key_flow_, &diag_gate_)
#define SUZU_DIAG_GATE(g) (diag_gate_ = (g))
#else
#define SUZU_KEY_TRACE(name) ((void)0)
#define SUZU_DIAG_GATE(g) ((void)0)
#endif

}  // namespace

namespace {

// 宿主进程是否 AppContainer（UWP 应用、开始菜单搜索框等）。读不到令牌时按普通桌面程序处理。
bool IsCurrentProcessAppContainer() noexcept {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }
  DWORD is_ac = 0;
  DWORD len = 0;
  const bool ok = GetTokenInformation(token, TokenIsAppContainer, &is_ac, sizeof(is_ac), &len) != FALSE;
  CloseHandle(token);
  return ok && is_ac != 0;
}

constexpr wchar_t kPopupMenuOwnerClass[] = L"SuzuTipPopupMenuOwner";
std::mutex g_popup_menu_class_mu;
ATOM g_popup_menu_class_atom = 0;

HINSTANCE ResolveCurrentModuleInstance() noexcept {
  HMODULE mod = nullptr;
  if (GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCWSTR>(&ResolveCurrentModuleInstance), &mod) &&
      mod != nullptr) {
    return mod;
  }
  return GetModuleHandleW(nullptr);
}

LRESULT CALLBACK PopupMenuOwnerWndProc(HWND hwnd,
                                       UINT msg,
                                       WPARAM wp,
                                       LPARAM lp) noexcept {
  if (msg == WM_SETCURSOR) {
    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)));
    return TRUE;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

bool EnsurePopupMenuOwnerClassRegistered(HINSTANCE hinst) noexcept {
  std::lock_guard<std::mutex> lock(g_popup_menu_class_mu);
  if (g_popup_menu_class_atom != 0) {
    return true;
  }
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = &PopupMenuOwnerWndProc;
  wc.hInstance = hinst;
  wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  wc.lpszClassName = kPopupMenuOwnerClass;
  ATOM atom = RegisterClassExW(&wc);
  if (atom == 0 && GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
    UnregisterClassW(kPopupMenuOwnerClass, hinst);
    atom = RegisterClassExW(&wc);
  }
  g_popup_menu_class_atom = atom;
  return g_popup_menu_class_atom != 0;
}

// 同线程不可见辅助窗口作为 TrackPopupMenuEx 的 owner，隔离宿主窗口的 WM_SETCURSOR。
// 不使用 HWND_MESSAGE（否则外部点击无法收起菜单），也不调用 SetForegroundWindow（避免抢焦点）。
class PopupMenuHostWindow {
 public:
  explicit PopupMenuHostWindow(HWND host_owner) noexcept {
    if (!host_owner || !IsWindow(host_owner)) return;
    HINSTANCE hinst = ResolveCurrentModuleInstance();
    if (!EnsurePopupMenuOwnerClassRegistered(hinst)) return;
    const DWORD this_thread = GetCurrentThreadId();
    HWND root_owner = GetAncestor(host_owner, GA_ROOT);
    HWND parent_owner =
        (root_owner && IsWindow(root_owner) &&
         GetWindowThreadProcessId(root_owner, nullptr) == this_thread)
            ? root_owner
            : host_owner;
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kPopupMenuOwnerClass, L"", WS_POPUP, 0, 0, 0, 0,
                            parent_owner, nullptr, hinst, nullptr);
  }

  ~PopupMenuHostWindow() {
    if (hwnd_ != nullptr) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
  }

  PopupMenuHostWindow(const PopupMenuHostWindow&) = delete;
  PopupMenuHostWindow& operator=(const PopupMenuHostWindow&) = delete;

  HWND get() const noexcept { return hwnd_; }

 private:
  HWND hwnd_ = nullptr;
};

}  // namespace

bool HostWindowRect(RECT& out) noexcept {
  GUITHREADINFO gti{};
  gti.cbSize = sizeof(gti);
  HWND hwnd = nullptr;
  if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) && gti.hwndFocus != nullptr) {
    hwnd = GetAncestor(gti.hwndFocus, GA_ROOT);
  }
  if (hwnd == nullptr) {
    hwnd = GetForegroundWindow();
  }
  return hwnd != nullptr && GetWindowRect(hwnd, &out) != FALSE;
}

TextService::TextService(std::wstring pipe_override)
    : ipc_client_(std::move(pipe_override)) {}

TextService::~TextService() {
  Deactivate();
}

bool TextService::CanSwitch() const noexcept {
  return composition_ == nullptr && !key_flow_.composing() && swap_state_ == SwapState::kIdle &&
         voice_state_ == VoiceState::kIdle && !voice_hold_.down() && !candidate_window_.Showing() &&
         !menu_open_ && LiveEditSessions()->load() == 0;
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  try {
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
      *ppv = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
      *ppv = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
      *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
      *ppv = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextLayoutSink)) {
      *ppv = static_cast<ITfTextLayoutSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextEditSink)) {
      *ppv = static_cast<ITfTextEditSink*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP_(ULONG) TextService::AddRef() {
  return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
}

STDMETHODIMP_(ULONG) TextService::Release() {
  const ULONG remaining =
      ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
  if (remaining == 0) {
    delete this;
  }
  return remaining;
}

STDMETHODIMP TextService::Activate(ITfThreadMgr* thread_mgr,
                                   TfClientId client_id) {
  return ActivateEx(thread_mgr, client_id, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* thread_mgr,
                                     TfClientId client_id,
                                     DWORD flags) {
  if (thread_mgr == nullptr) return E_INVALIDARG;
  try {
    Deactivate();
    thread_mgr_ = thread_mgr;
    thread_mgr_->AddRef();
    client_id_ = client_id;
    const bool secure_mode = (flags & TF_TMAE_SECUREMODE) != 0;
    ipc_client_.SetSecureMode(secure_mode);
    candidate_window_.Attach(thread_mgr, IsCurrentProcessAppContainer());
    key_flow_.SetConsoleHost((flags & TF_TMAE_CONSOLE) != 0);
#ifdef SUZU_TIP_DIAG
    {
      HMODULE self = nullptr;
      wchar_t tip_path[MAX_PATH]{};
      if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(&IsUsableToastAnchor), &self)) {
        GetModuleFileNameW(self, tip_path, MAX_PATH);
      }
      SUZU_DIAG("activate flags=0x%lX console=%d appcontainer=%d tip=%ls build=%s %s",
                static_cast<unsigned long>(flags), (flags & TF_TMAE_CONSOLE) ? 1 : 0,
                IsCurrentProcessAppContainer() ? 1 : 0, tip_path, __DATE__, __TIME__);
    }
#endif
    if (!AdviseSinks()) {
      Deactivate();
      return E_FAIL;
    }
    active_ = true;
    Microsoft::WRL::ComPtr<ModeButton> button;
    button.Attach(new (std::nothrow) ModeButton(this, secure_mode));
    if (button && button->Attach(thread_mgr_)) mode_button_ = std::move(button);
    // 切到 Suzu 时光标可能已经在某个输入框里（包括密码框），TSF 不会再发
    // OnSetFocus，这里主动读一次。
    ITfDocumentMgr* dim = nullptr;
    if (SUCCEEDED(thread_mgr_->GetFocus(&dim)) && dim != nullptr) {
      OnSetFocus(dim, nullptr);
      dim->Release();
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::Deactivate() {
  active_ = false;
  CancelActiveMenuIfTracking();
  try {
    if (auto button = std::move(mode_button_)) button->Detach();
    UnadviseSinks();
    VoiceStop(/*keep=*/true);
    StopVoiceTimer();
    // 切走输入法（如 Win+Space）时在组合所在的文档里结束它，不留预编辑残字。
    EndCompositionIfAny();
    key_flow_.Reset();
    ctrl_tap_.Reset();
    InputWatch::Stop();
    focus_secure_ = false;
    focus_info_known_ = false;
    menu_state_uncertain_ = false;
    candidate_window_.Destroy();
    // Drop idle pipe connection on deactivate so inactive hosts don't hold slots.
    ipc_client_.AdvanceFocusGeneration();
    ipc_client_.Disconnect();
    if (thread_mgr_ != nullptr) {
      thread_mgr_->Release();
      thread_mgr_ = nullptr;
    }
    client_id_ = TF_CLIENTID_NULL;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

bool TextService::AdviseSinks() {
  if (thread_mgr_ == nullptr) return false;

  ITfSource* source = nullptr;
  if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource,
                                            reinterpret_cast<void**>(&source))) &&
      source != nullptr) {
    source->AdviseSink(IID_ITfThreadMgrEventSink,
                       static_cast<ITfThreadMgrEventSink*>(this),
                       &thread_mgr_sink_cookie_);
    source->Release();
  }
  // 按键回调由外壳登记并转发，这里不登记：同一个客户端编号只能有一个。
  return thread_mgr_sink_cookie_ != TF_INVALID_COOKIE;
}

void TextService::UnadviseSinks() {
  CancelSwap();
  StopContextTimer();
  StopRefreshTimer();
  StopHintTimer();
  StopEnglishTimer();
  UnadviseLayoutSink();
  if (thread_mgr_ == nullptr) return;

  if (thread_mgr_sink_cookie_ != TF_INVALID_COOKIE) {
    ITfSource* source = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource,
                                              reinterpret_cast<void**>(&source))) &&
        source != nullptr) {
      source->UnadviseSink(thread_mgr_sink_cookie_);
      source->Release();
    }
    thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
  }
}

bool TextService::IsWin32PasswordFocus() noexcept {
  HWND focused = GetFocus();
  if (focused == nullptr) {
    return false;
  }
  const LONG style = GetWindowLongW(focused, GWL_STYLE);
  return (style & ES_PASSWORD) != 0;
}

bool TextService::IsKeyboardDisabled(ITfContext* context) noexcept {
  return context == nullptr ||
         ReadContextCompartmentFlag(context, GUID_COMPARTMENT_KEYBOARD_DISABLED) ||
         ReadContextCompartmentFlag(context, GUID_COMPARTMENT_EMPTYCONTEXT);
}

std::string TextService::CurrentHostAppId() {
  wchar_t buf[MAX_PATH * 4]{};
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return "unknown.exe";
  }
  std::wstring name = std::filesystem::path(buf).filename().wstring();
  std::string utf8;
  if (!transport::WideToUtf8(name, utf8)) {
    return "unknown.exe";
  }
  return utf8;
}

KeyStateInput TextService::BuildKeyStateForEvent(WPARAM wparam,
                                                 LPARAM lparam,
                                                 bool key_up) const noexcept {
  KeyStateInput in;
  in.vk = static_cast<uint32_t>(wparam);
  // TSF reports VK_SHIFT for both Shift keys; the scan code tells them apart.
  if (in.vk == VK_SHIFT && ScanCodeOf(lparam) == 0x36) {
    in.vk = VK_RSHIFT;
  }
  in.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  in.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  in.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
  in.win = (GetKeyState(VK_LWIN) & 0x8000) != 0 ||
           (GetKeyState(VK_RWIN) & 0x8000) != 0;
  in.caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
  in.key_up = key_up;
  return in;
}

void TextService::ResetInputState() {
  CancelSwap();
  StopHintTimer();
  StopEnglishTimer();
  english_key_ms_ = 0;
  candidate_window_.Hide();
  key_flow_.Reset((GetKeyState(VK_SHIFT) & 0x8000) != 0);
  ctrl_tap_.Reset();
  menu_state_uncertain_ = false;
  InputWatch::Stop();
}

STDMETHODIMP TextService::OnSetFocus(BOOL foreground) {
  SUZU_DIAG("thread-focus foreground=%d shift_held=%d", foreground ? 1 : 0, (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0);
  try {
    if (!foreground) {
      CancelActiveMenuIfTracking();
      VoiceStop(/*keep=*/true);
      EndCompositionIfAny();
      ResetInputState();
      ipc_client_.AdvanceFocusGeneration();
      ResetHostTracking();
      // 不等服务回复：断开连接时服务端会销毁会话，失焦不该让宿主多等。
      ipc_client_.ClearActivation();
      ipc_client_.Disconnect();
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

// OnTestKeyDown only decides; TSF may call it several times for one key, or not
// follow it with OnKeyDown. 例外是 Caps Lock 按下与 Ctrl/Alt 组合键：
// 它们在 OnTestKeyDown 与 OnKeyDown 中先到的那个里发给服务，后到的只报告结果。
STDMETHODIMP TextService::OnTestKeyDown(ITfContext* context,
                                        WPARAM wparam,
                                        LPARAM lparam,
                                        BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  SUZU_KEY_TRACE("TestKeyDown");
  StopHintTimer();  // 已经开始按键，不用再提示
  try {
    if (IsKeyboardDisabled(context)) {
      SUZU_DIAG_GATE(DiagDisabledReason(context));
      return S_OK;
    }
    // 密码框：按键一律交给应用，不经过 IPC，不依赖服务端记住 secure_input。
    if (IsSecureFocus(context)) {
      SUZU_DIAG_GATE("secure");
      return S_OK;
    }
    if (VoiceKeyDown(context, wparam, lparam, eaten)) return S_OK;
    const KeyStateInput ks = BuildKeyStateForEvent(wparam, lparam, false);
    // 光标换词候选显示着：数字键选词；别的键让候选消失，键本身照常处理。
    // 还在查（候选没出来）时按了键，也作废这次请求，免得打字中途冒出换词候选。
    if (swap_state_ != SwapState::kIdle && !KeyFlow::IsModifierKey(ks.vk)) {
      const int d = SwapDigitIndex(ks);
      if (swap_state_ == SwapState::kShown && d >= 0 && static_cast<size_t>(d) < swap_options_.size()) {
        *eaten = TRUE;
        return S_OK;
      }
      CancelSwap();
    }
    NoteTypingKey(ks.vk);
    NoteShiftPress(ks.vk, lparam);
    NoteCtrlPress(ks, lparam);
    // Caps Lock：和 Shift 松开一样，在先到的回调里发给 Rime（见 KeyFlow::OnCapsDown）。
    if (ks.vk == VK_CAPITAL) {
      *eaten = HandleCapsDown(context, ks, lparam) ? TRUE : FALSE;
      return S_OK;
    }
    // 英文模式下按键不会发给服务，服务掉线后没人重连；在这里按退避节奏恢复，
    // 并在判断前把中英文镜像校正到服务端当前状态。
    if (!KeyFlow::IsModifierKey(ks.vk)) {
      RestoreServerSession(context, /*may_edit=*/false);
      NoteEnglishKey();
    }
    const TranslatedKey tk =
        TranslateVirtualKeyWithLayout(ks, ScanCodeOf(lparam), nullptr);
    // 漏掉了 Caps 按下：先补发，把组字清掉或上屏，这个键再交给应用。
    if (tk.valid && !KeyFlow::IsModifierKey(ks.vk) && key_flow_.NeedsCapsResync(ks)) {
      key_flow_.MarkCapsResynced();
      SendCapsLock(context, 0);
    }
    // Ctrl/Alt 组合键：先到的回调发给 Rime，Rime 处理了才吞（见 KeyFlow::OnChordDown）。
    switch (key_flow_.OnChordDown(ks, tk, static_cast<uint32_t>(GetMessageTime()), GetTickCount64())) {
      case KeyFlow::ChordDown::kSend: {
        bool sent = false;
        const bool handled = SendKeyToServer(context, ks, tk, &sent);
        key_flow_.SetChordEaten(handled, sent);
      }
        [[fallthrough]];
      case KeyFlow::ChordDown::kDone:
        *eaten = key_flow_.chord_eaten() ? TRUE : FALSE;
        if (!*eaten) {
          NotePassthroughKey(ks, lparam, key_flow_.chord_counted());
        }
        return S_OK;
      case KeyFlow::ChordDown::kNone:
        break;
    }
    // 服务没连上又没在组字：不声明吞掉，这个键由应用照常输入。
    *eaten = key_flow_.TestKeyDown(ks, tk) &&
                     (ipc_client_.IsConnected() || key_flow_.composing() ||
                      composition_ != nullptr)
                 ? TRUE
                 : FALSE;
    if (*eaten) {
      claimed_vk_ = ks.vk;
      claimed_lparam_ = lparam;
      claimed_time_ = GetMessageTime();
    } else {
      NotePassthroughKey(ks, lparam);
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* context,
                                    WPARAM wparam,
                                    LPARAM lparam,
                                    BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  SUZU_KEY_TRACE("KeyDown");
  StopHintTimer();
  try {
    if (IsKeyboardDisabled(context)) {
      SUZU_DIAG_GATE(DiagDisabledReason(context));
      return S_OK;
    }
    // 密码框：按键一律交给应用，不经过 IPC，不依赖服务端记住 secure_input。
    if (IsSecureFocus(context)) {
      SUZU_DIAG_GATE("secure");
      return S_OK;
    }
    if (VoiceKeyDown(context, wparam, lparam, eaten)) return S_OK;
    const KeyStateInput ks = BuildKeyStateForEvent(wparam, lparam, false);
    if (swap_state_ != SwapState::kIdle && !KeyFlow::IsModifierKey(ks.vk)) {
      const int d = SwapDigitIndex(ks);
      if (swap_state_ == SwapState::kShown && d >= 0 && static_cast<size_t>(d) < swap_options_.size()) {
        // 测试阶段已声明吞掉这个键，这里无论替换成败都吞掉，不让数字漏进文档。
        ChooseSwapOffer(context, static_cast<size_t>(d));
        *eaten = TRUE;
        return S_OK;
      }
      CancelSwap();
    }
    NoteTypingKey(ks.vk);
    NoteShiftPress(ks.vk, lparam);
    NoteCtrlPress(ks, lparam);
    if (ks.vk == VK_CAPITAL) {
      *eaten = HandleCapsDown(context, ks, lparam) ? TRUE : FALSE;
      return S_OK;
    }
    if (!KeyFlow::IsModifierKey(ks.vk)) {
      RestoreServerSession(context, /*may_edit=*/true);
      NoteEnglishKey();
    }
    const TranslatedKey tk =
        TranslateVirtualKeyWithLayout(ks, ScanCodeOf(lparam), nullptr);
    if (tk.valid && !KeyFlow::IsModifierKey(ks.vk) && key_flow_.NeedsCapsResync(ks)) {
      key_flow_.MarkCapsResynced();
      SendCapsLock(context, 0);
    }
    // Ctrl/Alt 组合键：先到的回调发给 Rime，Rime 处理了才吞（见 KeyFlow::OnChordDown）。
    switch (key_flow_.OnChordDown(ks, tk, static_cast<uint32_t>(GetMessageTime()), GetTickCount64())) {
      case KeyFlow::ChordDown::kSend: {
        bool sent = false;
        const bool handled = SendKeyToServer(context, ks, tk, &sent);
        key_flow_.SetChordEaten(handled, sent);
      }
        [[fallthrough]];
      case KeyFlow::ChordDown::kDone:
        *eaten = key_flow_.chord_eaten() ? TRUE : FALSE;
        if (!*eaten) {
          NotePassthroughKey(ks, lparam, key_flow_.chord_counted());
        }
        return S_OK;
      case KeyFlow::ChordDown::kNone:
        break;
    }
    // Same policy as the test; also covers OnKeyDown without a prior test.
    if (!key_flow_.TestKeyDown(ks, tk)) {
      NotePassthroughKey(ks, lparam);  // 与测试阶段是同一条消息时不会重复记
      return S_OK;
    }
    bool delivered = true;
    *eaten = SendKeyToServer(context, ks, tk, &delivered) ? TRUE : FALSE;
    if (!delivered && InsertClaimedChar(context, ks, tk, lparam)) {
      *eaten = TRUE;
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

bool TextService::InsertClaimedChar(ITfContext* context, const KeyStateInput& ks,
                                    const TranslatedKey& tk, LPARAM lparam) {
  if (context == nullptr || ks.vk != claimed_vk_ || lparam != claimed_lparam_ ||
      GetMessageTime() != claimed_time_ || ks.ctrl || ks.alt || ks.win ||
      !KeyFlow::IsPrintableKeysym(tk.keycode)) {
    return false;
  }
  claimed_vk_ = 0;
  // 只同步写：排队的写入可能落在后面的键之后，顺序会乱。
  auto done = std::make_shared<bool>(false);
  const wchar_t ch = static_cast<wchar_t>(tk.keycode);
  auto* session = new (std::nothrow) LambdaEditSession(
      [self = ComRef<TextService>(this), ctx = ComRef<ITfContext>(context), ch,
       done](TfEditCookie ec) {
        ITfInsertAtSelection* insert = nullptr;
        if (FAILED(ctx.get()->QueryInterface(IID_ITfInsertAtSelection,
                                             reinterpret_cast<void**>(&insert))) ||
            insert == nullptr) {
          return;
        }
        self.get()->last_own_edit_ms_ = GetTickCount64();
        ITfRange* range = nullptr;
        if (SUCCEEDED(insert->InsertTextAtSelection(ec, 0, &ch, 1, &range))) {
          *done = true;
          if (range != nullptr) {
            range->Collapse(ec, TF_ANCHOR_END);
            TF_SELECTION sel{};
            sel.range = range;
            sel.style.ase = TF_AE_NONE;
            sel.style.fInterimChar = FALSE;
            ctx.get()->SetSelection(ec, 1, &sel);
            range->Release();
          }
        }
        insert->Release();
      });
  if (session == nullptr) return false;
  HRESULT hr_session = S_OK;
  context->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READWRITE,
                              &hr_session);
  session->Release();
  return *done;
}

bool TextService::SendKeyToServer(ITfContext* context, const KeyStateInput& ks,
                                  const TranslatedKey& tk, bool* delivered) {
  // The host ended our composition earlier: clear Rime's input first so
  // this key does not continue the old pinyin.
  if (key_flow_.TakeClearPending()) {
    protocol::SnapshotResponse cleared;
    ipc_client_.SendCommand(kCmdClearComposition, 0, cleared);
  }

  // 测试阶段发现服务重启过，那里不能改文档：先把旧拼音收尾，免得被这个键的组字盖掉。
  if (composition_orphaned_ && composition_ != nullptr) {
    KeepUnfinishedInput(context);
  }

  protocol::SnapshotResponse snap;
#ifdef SUZU_TIP_DIAG
  static thread_local diag::RepeatWatch repeat_watch;
  if (const unsigned streak = repeat_watch.OnKeyDown(ks.vk)) {
    SUZU_DIAG("repeat streak=%u (同一个键连续快速按下)", streak);
  }
  const ULONGLONG diag_t0 = diag::NowUs();
#else
  (void)ks;
#endif
  const int32_t late_ms = key_lag_.Begin(static_cast<uint32_t>(GetMessageTime()), GetTickCount());
  const bool key_ok = ipc_client_.ProcessKey(tk.keycode, tk.modifiers, snap, late_ms);
  const uint32_t took_ms = key_lag_.End(GetTickCount());
#ifdef SUZU_TIP_DIAG
  {
    const ULONGLONG rtt_us = diag::NowUs() - diag_t0;
    if (!key_ok || rtt_us > 80000) {
      SUZU_DIAG("key rtt=%llu us ok=%d server_err=%d connected=%d composing=%d (失败则回给应用)",
                rtt_us, key_ok ? 1 : 0, static_cast<int>(ipc_client_.last_error()),
                ipc_client_.IsConnected() ? 1 : 0, key_flow_.composing() ? 1 : 0);
    }
  }
#endif
  if (delivered != nullptr) *delivered = key_ok;
  if (!key_ok) {
    // Server unavailable, too slow or rejected the key: the key goes to the
    // application, and the pinyin typed so far stays as plain text.
    if (key_flow_.composing() || composition_ != nullptr) {
      if (ks.vk == VK_ESCAPE) {
        ApplySnapshot(context, protocol::SnapshotResponse{});  // 本来就是要取消
      } else {
        KeepUnfinishedInput(context);
      }
    }
    // 服务只是拒绝了这个键、连接还在：它那边的输入串也要清掉，否则下个键会接着旧拼音。
    if (ipc_client_.IsConnected()) {
      key_flow_.OnCompositionTerminated();
    }
    SyncMode(false, key_flow_.ascii_mode());
    return false;
  }

  // 应用要拿这个组合键去改选区或文字：先结束组字（见 KeyFlow::OnRefusedChord）。
  if (!snap.handled && snap.composing && snap.commit_text.empty()) {
    const KeyFlow::RefusedChord refused = KeyFlow::OnRefusedChord(ks);
    if (refused != KeyFlow::RefusedChord::kKeep) {
      SyncMode(true, snap.ascii_mode);
      protocol::SnapshotResponse cleared;
      if (ipc_client_.SendCommand(kCmdClearComposition, 0, cleared)) {
        SyncMode(false, cleared.ascii_mode);
      } else {
        key_flow_.OnCompositionTerminated();  // 下一个键之前再清
      }
      ApplySnapshot(context, protocol::SnapshotResponse{});
      return refused == KeyFlow::RefusedChord::kCancelOnly;
    }
  }

  const bool prev_ascii = key_flow_.ascii_mode();
  SyncMode(snap.composing, snap.ascii_mode);
  if (snap.handled || !snap.commit_text.empty() || composition_ != nullptr) {
    ApplySnapshot(context, snap);
  }
  if (snap.handled && (ks.ctrl || ks.alt || (ks.vk >= VK_F1 && ks.vk <= VK_F12))) {
    ShowModeToast(context, snap, prev_ascii);  // 切换键设成了组合键或 F 键
  }
  if (!snap.commit_text.empty()) {
    PushHostContext(context);
  }
  // 排过队的键没等模型，等得久的键可能没等到结果：停手后都要补排。
  catching_up_ = snap.composing && (catching_up_ || late_ms >= kSlowKeyMs || took_ms >= static_cast<uint32_t>(kSlowKeyMs));
  if (catching_up_ && composition_ != nullptr && ipc_client_.CanCatchUp()) {
    StartRefreshTimer();
  } else {
    StopRefreshTimer();
  }
  return snap.handled;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext* context,
                                      WPARAM wparam,
                                      LPARAM lparam,
                                      BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  SUZU_KEY_TRACE("TestKeyUp");
  try {
    *eaten = HandleKeyUp(context, wparam, lparam, /*is_test=*/true) ? TRUE : FALSE;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* context,
                                  WPARAM wparam,
                                  LPARAM lparam,
                                  BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  SUZU_KEY_TRACE("KeyUp");
  try {
    *eaten = HandleKeyUp(context, wparam, lparam, /*is_test=*/false) ? TRUE : FALSE;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

// 鼠标键正按着，或上次查过之后按过。两种查法都看：GetAsyncKeyState 的最低位会被别的程序先读走
// （设置程序的点击监视就一直在读），GetKeyState 的最低位每按一次翻转，但只反映本线程收到的点击。
bool TextService::MouseUsedSinceLastCheck() noexcept {
  bool used = false;
  uint32_t toggles = 0;
  for (const int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
    used |= (GetAsyncKeyState(vk) & 0x8001) != 0;
    toggles = toggles << 1 | (GetKeyState(vk) & 1);
  }
  return std::exchange(mouse_toggles_, toggles) != toggles || used;
}

// A lone Shift tap (press and release with nothing in between) is sent to
// Rime as press + release so its ascii_composer can switch input mode.
//
// 切换在 OnTestKeyUp 与 OnKeyUp 中先到的那个里做。普通程序里 TSF 先调
// OnTestKeyUp，声明吞掉后再调 OnKeyUp；控制台（conhost、Windows Terminal 用
// TF_TMAE_CONSOLE 激活 TSF）里 OnTestKeyUp 声明吞掉后不保证再调 OnKeyUp，只在
// OnKeyUp 里切换就会一直不生效。小狼毫（WeaselTSF/KeyEventSink.cpp）同样在两个
// 回调里先到先处理，并用 _fTestKeyUpPending 让后到的那个只报告结果。
bool TextService::HandleKeyUp(ITfContext* context, WPARAM wparam,
                              LPARAM lparam, bool is_test) {
  if (IsKeyboardDisabled(context)) {
    SUZU_DIAG_GATE(DiagDisabledReason(context));
    return false;
  }
  // 密码框：按键一律交给应用，不经过 IPC，不依赖服务端记住 secure_input。
  if (IsSecureFocus(context)) {
    SUZU_DIAG_GATE("secure");
    return false;
  }
  if (VoiceKeyUp(wparam, lparam)) return true;
  const KeyStateInput ks = BuildKeyStateForEvent(wparam, lparam, true);
  if (ks.vk == VK_CAPITAL) {
    return key_flow_.OnCapsUp(GetTickCount64());
  }
  if (ctrl_tap_.pending()) {
    const bool ctrl = CtrlTap::IsCtrlKey(ks.vk);
    const bool other = ctrl && (InputWatch::Stop() | MouseUsedSinceLastCheck());
    if (ctrl_tap_.OnKeyUp(ks, GetTickCount64(), other)) return SendModifierTap(context, ks);
  }
  const KeyFlow::ShiftUp action = key_flow_.OnKeyUp(
      ks, static_cast<uint32_t>(GetMessageTime()), GetTickCount64(),
      key_flow_.shift_press_seen() && MouseUsedSinceLastCheck());
#ifdef SUZU_TIP_DIAG
  if (action != KeyFlow::ShiftUp::kPass) {
    SUZU_DIAG("shift-up cb=%s action=%s eaten_before=%d openclose=%ld conv=%ld", is_test ? "test" : "real",
              action == KeyFlow::ShiftUp::kToggle ? "toggle" : "done(dup/chord)", key_flow_.shift_up_eaten() ? 1 : 0,
              DiagThreadCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE),
              DiagThreadCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION));
  }
#else
  (void)is_test;
#endif
  switch (action) {
    case KeyFlow::ShiftUp::kPass:
      return false;
    case KeyFlow::ShiftUp::kDone:
      return key_flow_.shift_up_eaten();
    case KeyFlow::ShiftUp::kToggle:
      break;
  }
  const bool eaten = SendModifierTap(context, ks);
  key_flow_.SetShiftUpEaten(eaten);
  return eaten;
}

bool TextService::HandleCapsDown(ITfContext* context, const KeyStateInput& ks,
                                 LPARAM lparam) {
  const bool repeat = ((static_cast<ULONG_PTR>(lparam) >> 30) & 1) != 0;
  const ULONGLONG now = GetTickCount64();
  switch (key_flow_.OnCapsDown(repeat, static_cast<uint32_t>(GetMessageTime()), now)) {
    case KeyFlow::CapsDown::kPass:
      return false;
    case KeyFlow::CapsDown::kDone:
      return key_flow_.caps_eaten();
    case KeyFlow::CapsDown::kSend:
      break;
  }
  const bool eaten = SendCapsLock(context, KeyFlow::CapsPressModifiers(ks));
  key_flow_.SetCapsEaten(eaten);
  // 配置里 good_old_caps_lock 为 false 时，Rime 把 Caps 当中英切换键吞掉，系统却已经
  // 翻转了大写状态：此刻大写开着就点按一次还原，否则字母会变成大写。随包配置是 true，
  // Rime 交还系统，不走这里。
  if (eaten && ks.caps_lock) {
    key_flow_.ArmCapsInjectGuard(now);
    InjectCapsLockTap();
  }
  return eaten;
}

bool TextService::SendCapsLock(ITfContext* context, int32_t modifiers) {
  // 服务刚重启时先校正镜像，再按真实状态比较。
  RestoreServerSession(context, /*may_edit=*/true);
  protocol::SnapshotResponse snap;
  if (!ipc_client_.ProcessKey(kXkCapsLock, modifiers, snap)) {
    // 服务不可用：不吞键，已打的拼音留成文字，与 OnKeyDown 的失败处理一致。
    if (key_flow_.composing() || composition_ != nullptr) {
      KeepUnfinishedInput(context);
    }
    // 服务只是拒绝了这个键、连接还在：它那边的输入串也要清掉，否则下个键会接着旧拼音。
    if (ipc_client_.IsConnected()) {
      key_flow_.OnCompositionTerminated();
    }
    SyncMode(false, key_flow_.ascii_mode());
    return false;
  }
  SyncMode(snap.composing, snap.ascii_mode);
  if (snap.handled || !snap.commit_text.empty() || composition_ != nullptr) {
    ApplySnapshot(context, snap);
  }
  if (!snap.commit_text.empty()) {
    PushHostContext(context);
  }
  return snap.handled;
}

void TextService::SyncMode(bool composing, bool ascii) {
  key_flow_.OnSnapshot(composing, ascii);
  if (auto button = mode_button_) button->Update(ascii);
}

void TextService::SetSecureFocus(bool secure) {
  focus_secure_ = secure;
  if (auto button = mode_button_) button->SetRestricted(secure);
}

bool TextService::IsMenuInputBusy() const noexcept {
  return composition_ != nullptr || key_flow_.composing() ||
         swap_state_ != SwapState::kIdle || voice_state_ != VoiceState::kIdle ||
         voice_hold_.down();
}

void TextService::CancelActiveMenuIfTracking() noexcept {
  if (menu_tracking_) {
    EndMenu();
  }
}

HWND TextService::ResolvePopupMenuOwner(ITfContext* context) const noexcept {
  const DWORD this_thread = GetCurrentThreadId();
  auto valid = [this_thread](HWND hwnd) noexcept {
    return hwnd != nullptr && IsWindow(hwnd) &&
           GetWindowThreadProcessId(hwnd, nullptr) == this_thread;
  };

  auto try_context_wnd = [&](ITfContext* ctx) noexcept -> HWND {
    if (!ctx) return nullptr;
    HWND hwnd = nullptr;
    Microsoft::WRL::ComPtr<ITfContextView> view;
    if (SUCCEEDED(ctx->GetActiveView(&view)) && view) {
      if (FAILED(view->GetWnd(&hwnd))) hwnd = nullptr;
    }
    return valid(hwnd) ? hwnd : nullptr;
  };

  if (HWND hwnd = try_context_wnd(context)) return hwnd;
  if (HWND hwnd = GetFocus(); valid(hwnd)) return hwnd;
  if (HWND hwnd = GetForegroundWindow(); valid(hwnd)) return hwnd;
  return nullptr;
}

bool TextService::CanUseIndicatorOnContext(ITfContext* context) {
  if (!active_ || !context) return false;
  if (IsKeyboardDisabled(context)) return false;
  if (IsSecureFocus(context)) return false;
  return focus_info_known_ && !focus_secure_ && !IsWin32PasswordFocus();
}

HRESULT TextService::ShowInputMenu(POINT pt, const RECT* area) noexcept {
  Microsoft::WRL::ComPtr<TextService> keep_alive(this);
  if (!active_ || !thread_mgr_ || menu_open_ || focus_secure_) return S_FALSE;

  struct FlagGuard {
    bool& flag;
    explicit FlagGuard(bool& f) noexcept : flag(f) { flag = true; }
    ~FlagGuard() { flag = false; }
  };

  FlagGuard open_guard(menu_open_);
  try {
    Microsoft::WRL::ComPtr<ITfDocumentMgr> doc;
    Microsoft::WRL::ComPtr<ITfContext> context;
    if (SUCCEEDED(thread_mgr_->GetFocus(&doc)) && doc) {
      if (FAILED(doc->GetTop(&context))) context.Reset();
    }

    if (!CanUseIndicatorOnContext(context.Get())) return S_FALSE;

    HWND host_owner = ResolvePopupMenuOwner(context.Get());
    if (!host_owner) return S_FALSE;

    const uint32_t gen_before = ipc_client_.focus_generation();
    RestoreServerSession(context.Get(), /*may_edit=*/true,
                         /*sync_uncertain=*/false);
    if (!active_ || focus_secure_ || ipc_client_.focus_generation() != gen_before) {
      return S_FALSE;
    }

    protocol::InputMenuStateResponse state{};
    if (!ipc_client_.GetInputMenuState(state)) return S_FALSE;
    if (!active_ || focus_secure_ || ipc_client_.focus_generation() != gen_before) {
      return S_FALSE;
    }
    if (menu_state_uncertain_ && state.has_session) {
      SyncMode(key_flow_.composing(), state.ascii_mode);
      menu_state_uncertain_ = false;
    }

    const bool busy_input = IsMenuInputBusy();
    const bool desktop_ok =
        !IpcSessionClient::IsCurrentProcessRestrictedForDesktopMenu();

    menu::InputMenuViewState view{};
    view.has_session = state.has_session;
    view.input_options_enabled =
        state.has_session && !busy_input &&
        (state.allowed_actions & protocol::kMenuAllowInputOptions) != 0;
    view.ascii_mode = state.ascii_mode;
    view.traditionalization = state.traditionalization;
    view.ascii_punct = state.ascii_punct;
    view.ai_state = state.ai_state;
    view.allow_ai_control =
        desktop_ok &&
        (state.allowed_actions & protocol::kMenuAllowAiControl) != 0;
    view.allow_open_settings =
        desktop_ok &&
        (state.allowed_actions & protocol::kMenuAllowOpenSettings) != 0;
    view.allow_sync =
        desktop_ok && (state.allowed_actions & protocol::kMenuAllowSync) != 0;
    view.allow_open_user_dir =
        desktop_ok &&
        (state.allowed_actions & protocol::kMenuAllowOpenUserDir) != 0;

    menu::UniqueMenu popup = menu::BuildInputMenu(view);
    if (!popup) return E_FAIL;

    TPMPARAMS params{};
    TPMPARAMS* pparams = nullptr;
    UINT flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    if (area) {
      params.cbSize = sizeof(params);
      params.rcExclude = *area;
      pparams = &params;
      flags |= TPM_VERTICAL;
    } else if (pt.x == 0 && pt.y == 0) {
      GetCursorPos(&pt);
    }

    PopupMenuHostWindow menu_host(host_owner);
    HWND track_owner = menu_host.get() ? menu_host.get() : host_owner;
    UINT picked = 0;
    {
      FlagGuard tracking_guard(menu_tracking_);
      picked = static_cast<UINT>(
          TrackPopupMenuEx(popup.get(), flags, pt.x, pt.y, track_owner, pparams));
    }
    if (picked == 0) return S_OK;
    if (!active_ || !thread_mgr_ || focus_secure_ ||
        ipc_client_.focus_generation() != gen_before) {
      return S_FALSE;
    }

    Microsoft::WRL::ComPtr<ITfDocumentMgr> post_doc;
    Microsoft::WRL::ComPtr<ITfContext> post_ctx;
    if (FAILED(thread_mgr_->GetFocus(&post_doc)) || !post_doc ||
        FAILED(post_doc->GetTop(&post_ctx)) || post_ctx.Get() != context.Get() ||
        !CanUseIndicatorOnContext(post_ctx.Get())) {
      return S_FALSE;
    }

    const protocol::InputMenuCommand cmd = menu::CommandFromMenuId(picked);
    if (cmd == protocol::InputMenuCommand::kNone) return S_FALSE;
    if (protocol::IsInputOptionMenuCommand(cmd) && IsMenuInputBusy()) {
      return S_FALSE;
    }

    protocol::ExecuteInputMenuCommandResponse resp{};
    if (!ipc_client_.ExecuteInputMenuCommand(cmd, resp)) {
      if (protocol::IsInputOptionMenuCommand(cmd)) {
        menu_state_uncertain_ = true;
      }
      return S_FALSE;
    }
    if (resp.status == protocol::InputMenuExecStatus::kApplied &&
        resp.has_ascii_mode) {
      menu_state_uncertain_ = false;
      SyncMode(resp.composing, resp.ascii_mode);
    } else if (protocol::IsInputOptionMenuCommand(cmd) &&
               resp.status != protocol::InputMenuExecStatus::kRejected) {
      menu_state_uncertain_ = true;
    }
    return resp.status == protocol::InputMenuExecStatus::kRejected ? S_FALSE
                                                                   : S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

HRESULT TextService::ToggleInputMode() noexcept {
  Microsoft::WRL::ComPtr<TextService> keep_alive(this);
  if (!active_ || !thread_mgr_ || menu_open_ || focus_secure_) return S_FALSE;
  try {
    Microsoft::WRL::ComPtr<ITfDocumentMgr> doc;
    Microsoft::WRL::ComPtr<ITfContext> context;
    if (FAILED(thread_mgr_->GetFocus(&doc)) || !doc ||
        FAILED(doc->GetTop(&context)) || !context || !active_) return S_FALSE;
    if (!CanUseIndicatorOnContext(context.Get())) return S_FALSE;
    if (swap_state_ != SwapState::kIdle ||
        voice_state_ != VoiceState::kIdle || voice_hold_.down()) {
      return S_FALSE;
    }

    const uint32_t gen_before = ipc_client_.focus_generation();
    RestoreServerSession(context.Get(), /*may_edit=*/true,
                         /*sync_uncertain=*/false);
    if (!active_ || focus_secure_ ||
        ipc_client_.focus_generation() != gen_before ||
        !ipc_client_.IsConnected()) {
      return S_FALSE;
    }

    if (composition_ == nullptr && !key_flow_.composing() &&
        ipc_client_.CanInputMenu()) {
      protocol::InputMenuStateResponse state{};
      if (!ipc_client_.GetInputMenuState(state)) return S_FALSE;
      if (!active_ || focus_secure_ ||
          ipc_client_.focus_generation() != gen_before) {
        return S_FALSE;
      }
      if (!state.has_session ||
          (state.allowed_actions & protocol::kMenuAllowInputOptions) == 0) {
        return S_FALSE;
      }
      if (menu_state_uncertain_) {
        SyncMode(key_flow_.composing(), state.ascii_mode);
        menu_state_uncertain_ = false;
      }
      if (IsMenuInputBusy()) return S_FALSE;

      const protocol::InputMenuCommand cmd =
          state.ascii_mode ? protocol::InputMenuCommand::kSetAsciiModeOff
                           : protocol::InputMenuCommand::kSetAsciiModeOn;
      protocol::ExecuteInputMenuCommandResponse resp{};
      if (!ipc_client_.ExecuteInputMenuCommand(cmd, resp)) {
        menu_state_uncertain_ = true;
        return S_FALSE;
      }
      if (resp.status == protocol::InputMenuExecStatus::kApplied &&
          resp.has_ascii_mode) {
        menu_state_uncertain_ = false;
        const bool prev_ascii = state.ascii_mode;
        SyncMode(resp.composing, resp.ascii_mode);
        protocol::SnapshotResponse toast_snap{};
        toast_snap.composing = resp.composing;
        toast_snap.ascii_mode = resp.ascii_mode;
        ShowModeToast(context.Get(), toast_snap, prev_ascii);
        return S_OK;
      }
      if (resp.status != protocol::InputMenuExecStatus::kRejected) {
        menu_state_uncertain_ = true;
      }
      return S_FALSE;
    }

    KeyStateInput tap{};
    tap.vk = ipc_client_.ctrl_switch() ? VK_LCONTROL : VK_LSHIFT;
    bool switched = false;
    (void)SendModifierTap(context.Get(), tap, &switched);
    return switched ? S_OK : S_FALSE;
  } catch (...) {
    return E_FAIL;
  }
}

bool TextService::SendModifierTap(ITfContext* context,
                                  const KeyStateInput& ks,
                                  bool* out_switched) {
  if (out_switched) *out_switched = false;
  // 服务刚重启时先校正镜像，下面的“模式是否变了”才按真实状态比较。
  RestoreServerSession(context, /*may_edit=*/true);
  NoteEnglishKey();
  const bool ctrl = CtrlTap::IsCtrlKey(ks.vk);
  const int32_t keysym = ctrl ? 0xFFE3 : ks.vk == VK_RSHIFT ? 0xFFE2 : 0xFFE1;
  protocol::SnapshotResponse press;
  if (!ipc_client_.ProcessKey(keysym, 0, press)) {
    SUZU_DIAG("shift-tap ipc press failed err=%d connected=%d", static_cast<int>(ipc_client_.last_error()),
              ipc_client_.IsConnected() ? 1 : 0);
    return false;
  }
  protocol::SnapshotResponse release;
  if (!ipc_client_.ProcessKey(keysym, (ctrl ? kRimeControlMask : kRimeShiftMask) | kRimeReleaseMask,
                              release)) {
    SUZU_DIAG("shift-tap ipc release failed err=%d", static_cast<int>(ipc_client_.last_error()));
    return false;
  }
  const bool prev_ascii = key_flow_.ascii_mode();
  SyncMode(release.composing, release.ascii_mode);
  if (out_switched) {
    *out_switched = release.handled || (release.ascii_mode != prev_ascii) ||
                    !release.commit_text.empty();
  }
  SUZU_DIAG("shift-tap server press.handled=%d release.handled=%d ascii %d->%d composing=%d", press.handled ? 1 : 0,
            release.handled ? 1 : 0, prev_ascii ? 1 : 0, release.ascii_mode ? 1 : 0, release.composing ? 1 : 0);
  if (release.handled || !release.commit_text.empty() ||
      composition_ != nullptr) {
    ApplySnapshot(context, release);
  }
  ShowModeToast(context, release, prev_ascii);
  if (!release.commit_text.empty()) {
    PushHostContext(context);
  }
  return release.handled;
}

// 按切换键换了中英：在光标旁提示一下。
void TextService::ShowModeToast(ITfContext* context, const protocol::SnapshotResponse& release, bool prev_ascii) {
  if (!release.composing && release.ascii_mode != prev_ascii &&
      !focus_secure_) {
    RECT anchor{};
    const char* source = "none";
    if (QueryCaretAnchor(context, anchor)) {
      source = "tsf";
    } else if (FallbackCaretRect(anchor)) {
      source = "caret";
    } else if (has_valid_anchor_) {
      anchor = last_valid_anchor_rect_;
      source = "last";
    }
    // 宿主报的位置可能不可用（WezTerm 没在组字时报屏幕角落上高度为 0 的点），
    // 不可用就放在宿主窗口中央，免得提示框画到看不见的地方。
    RECT host{};
    const bool has_host = HostWindowRect(host);
    bool has_anchor = false;
    if (source[0] != 'n') {
      has_anchor = has_host ? IsUsableToastAnchor(anchor, host) : anchor.bottom > anchor.top;
    }
#ifdef SUZU_TIP_DIAG
    const RECT reported = anchor;
#endif
    if (has_anchor) {
      if (source[0] != 'l') {
        last_valid_anchor_rect_ = anchor;
        has_valid_anchor_ = true;
      }
    } else if (source[0] != 'l' && has_valid_anchor_ &&
               (!has_host || IsUsableToastAnchor(last_valid_anchor_rect_, host))) {
      // 宿主这次没报可用位置（WezTerm 只在组字时报）：用同一窗口里上次可用的位置
      anchor = last_valid_anchor_rect_;
      has_anchor = true;
      source = "last";
    } else if (has_host) {
      anchor = WindowToastAnchor(host);
      has_anchor = true;
      source = "window";
    }
    candidate_window_.ShowModeToast(release.ascii_mode, anchor, has_anchor);
    SUZU_DIAG("toast shown source=%s has_anchor=%d rect=%ld,%ld,%ld,%ld reported=%ld,%ld,%ld,%ld host=%ld,%ld,%ld,%ld",
              source, has_anchor ? 1 : 0, anchor.left, anchor.top, anchor.right, anchor.bottom, reported.left,
              reported.top, reported.right, reported.bottom, host.left, host.top, host.right, host.bottom);
  } else {
    SUZU_DIAG("toast skipped composing=%d changed=%d secure=%d", release.composing ? 1 : 0,
              release.ascii_mode != prev_ascii ? 1 : 0, focus_secure_ ? 1 : 0);
  }
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext* /*context*/,
                                         REFGUID /*rguid*/,
                                         BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  SUZU_DIAG("preserved-key called");
  return S_OK;
}

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr* /*dim*/) {
  return S_OK;
}

STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr* /*dim*/) {
  return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* dim_focus,
                                     ITfDocumentMgr* /*dim_prev_focus*/) {
  SUZU_DIAG("doc-focus has_dim=%d shift_held=%d", dim_focus ? 1 : 0, (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0);
  try {
    CancelActiveMenuIfTracking();
    VoiceStop(/*keep=*/true);
    // 先在原来的文档里结束组合，再切换：组合绑定在它所在的上下文上。
    EndCompositionIfAny();
    ResetInputState();
    UnadviseLayoutSink();
    has_valid_anchor_ = false;
    ipc_client_.AdvanceFocusGeneration();
    ResetHostTracking();
    focus_info_known_ = false;
    menu_state_uncertain_ = false;

    if (dim_focus == nullptr) {
      SetSecureFocus(false);
      ipc_client_.ClearActivation();
      ipc_client_.Disconnect();
      return S_OK;
    }

    ITfContext* context = nullptr;
    if (FAILED(dim_focus->GetTop(&context)) || context == nullptr) {
      return S_OK;
    }
    AdviseLayoutSink(context);

    // Read the field type and the text before the caret first (edit lock,
    // no IPC), then talk to the server outside the lock.
    std::string before;
    bool secure = false;
    // 浏览器等宿主此时常拿着文档锁，同步读会失败（TF_E_SYNCHRONOUS）。读不到时
    // 记为“未知”，第一次按键时在按键回调里再读（那里允许同步编辑会话）。
    const bool read_ok = ReadFocusInfo(context, before, secure);
    SetSecureFocus(secure);
    focus_info_known_ = read_ok;

    protocol::SnapshotResponse snap;
    if (ipc_client_.Activate(CurrentHostAppId(), secure, snap)) {
      SyncMode(snap.composing, snap.ascii_mode);
      LoadVoiceConfig();
      if (!secure && read_ok) {
        ipc_client_.SetHostContext(kContextSourceTsf, false, before);
      }
      if (!secure && snap.ascii_mode && ipc_client_.english_focus_hint()) {
        StartHintTimer();
      }
    }
    context->Release();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnPushContext(ITfContext* /*context*/) { return S_OK; }

STDMETHODIMP TextService::OnPopContext(ITfContext* context) {
  // 上下文被弹出后不能再在里面编辑，只放掉引用。
  if (context != nullptr && context == composition_context_) {
    DropCompositionRef();
  }
  return S_OK;
}

// Called inside the host's edit session: no IPC here. The server is told on
// the next real key (KeyFlow::TakeClearPending).
STDMETHODIMP TextService::OnCompositionTerminated(
    TfEditCookie ec_write,
    ITfComposition* composition) {
  try {
    // 切走时有的软件（如 Firefox）先自己结束组字，显示中的拼音会变成正文。与 EndCompositionIfAny
    // 一样清掉它；那边已经放手、清除还在排队时也会走到这里，所以不要求它仍是当前组字。
    ITfRange* range = nullptr;
    if (composition != nullptr && SUCCEEDED(composition->GetRange(&range)) && range != nullptr) {
      range->SetText(ec_write, 0, L"", 0);
      range->Release();
    }
    if (composition_ != nullptr && composition_ == composition) {
      if (composition_closed_) *composition_closed_ = true;
      DropCompositionRef();
      voice_lost_ = voice_state_ != VoiceState::kIdle;
    }
    key_flow_.OnCompositionTerminated();
    candidate_window_.Hide();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

void TextService::ApplySnapshotInEditSession(
    TfEditCookie ec,
    ITfContext* context,
    const protocol::SnapshotResponse& snap,
    RECT& out_anchor_rect) {
  // Empty = "no caret position"; ApplySnapshot then falls back to the last
  // valid anchor or waits for OnLayoutChange. A made-up default here would
  // pass IsValidAnchorRect and pin the window near the screen's top-left.
  out_anchor_rect = RECT{};
  if (context == nullptr) return;
  // 组合属于别的上下文：这个编辑 cookie 不能碰它，只放掉引用（切焦点时已结束）。
  if (composition_ != nullptr && composition_context_ != context) {
    DropCompositionRef();
  }

  ITfInsertAtSelection* insert_sel = nullptr;
  ITfContextComposition* ctx_comp = nullptr;
  context->QueryInterface(IID_ITfInsertAtSelection,
                          reinterpret_cast<void**>(&insert_sel));
  context->QueryInterface(IID_ITfContextComposition,
                          reinterpret_cast<void**>(&ctx_comp));

  // 1. Commit text if present.
  if (!snap.commit_text.empty()) {
    bool written = false;
    last_own_edit_ms_ = GetTickCount64();  // 随后的编辑通知是自己上屏带来的
    std::wstring commit_w;
    transport::Utf8ToWide(snap.commit_text, commit_w);
    if (composition_ != nullptr) {
      ITfRange* range = nullptr;
      if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
        written = SUCCEEDED(range->SetText(ec, 0, commit_w.c_str(),
                                           static_cast<LONG>(commit_w.size())));
        range->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = range;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        context->SetSelection(ec, 1, &sel);
        range->Release();
      }
      composition_->EndComposition(ec);
      if (composition_closed_) *composition_closed_ = true;
      DropCompositionRef();
    } else if (insert_sel != nullptr) {
      ITfRange* inserted = nullptr;
      written = SUCCEEDED(insert_sel->InsertTextAtSelection(
          ec, 0, commit_w.c_str(), static_cast<LONG>(commit_w.size()),
          &inserted));
      if (written && inserted != nullptr) {
        inserted->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = inserted;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        context->SetSelection(ec, 1, &sel);
        inserted->Release();
      }
    }
    // 编辑锁内不做 IPC：只记下，下一个请求发出前回报，核心据此撤回这次学习
    if (!written) ipc_client_.NoteCommitFailed(snap.commit_id);
  }

  // 2. Update or clear preedit composition.
  std::wstring preedit_w;
  transport::Utf8ToWide(snap.preedit, preedit_w);
  ITfRange* caret_range = nullptr;

  if (!preedit_w.empty()) {
    if (composition_ == nullptr && insert_sel != nullptr &&
        ctx_comp != nullptr) {
      ITfRange* range = nullptr;
      if (SUCCEEDED(insert_sel->InsertTextAtSelection(
              ec, TF_IAS_QUERYONLY, nullptr, 0, &range)) &&
          range != nullptr) {
        if (SUCCEEDED(ctx_comp->StartComposition(
                ec, range, static_cast<ITfCompositionSink*>(this),
                &composition_)) &&
            composition_ != nullptr) {
          composition_context_ = context;
          composition_context_->AddRef();
          composition_closed_ = std::make_shared<bool>(false);
        }
        range->Release();
      }
    }
    if (composition_ != nullptr) {
      shown_preedit_ = snap.preedit;
      ITfRange* range = nullptr;
      if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
        range->SetText(ec, 0, preedit_w.c_str(),
                       static_cast<LONG>(preedit_w.size()));
        ITfRange* caret = nullptr;
        if (SUCCEEDED(range->Clone(&caret)) && caret != nullptr) {
          caret->Collapse(ec, TF_ANCHOR_START);
          LONG shifted = 0;
          // 核心给的 preedit_caret 已按 UTF-16 码元计（suzu_core.h），直接用；
          // 预编辑里有汉字时（部分选词后的“没you”）不能再按 UTF-8 字节截取。
          const LONG target_pos = PreeditCaretPos(
              snap.preedit_caret, static_cast<LONG>(preedit_w.size()));
          caret->ShiftStart(ec, target_pos, &shifted, nullptr);
          composition_caret_offset_ = shifted;
          caret->Collapse(ec, TF_ANCHOR_START);
          TF_SELECTION sel{};
          sel.range = caret;
          sel.style.ase = TF_AE_NONE;
          sel.style.fInterimChar = FALSE;
          context->SetSelection(ec, 1, &sel);
          caret_range = caret;
        }
        range->Release();
      }
    }
  } else if (composition_ != nullptr) {
    ITfRange* range = nullptr;
    if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
      range->SetText(ec, 0, L"", 0);
      range->Release();
    }
    composition_->EndComposition(ec);
    if (composition_closed_) *composition_closed_ = true;
    DropCompositionRef();
  }

  // 3. Query caret screen rect for candidate window positioning.
  // Chromium/Electron hosts may return TS_E_NOLAYOUT immediately after SetText;
  // try caret_range first, then composition range, and never emit (0,0,0,0).
  ITfContextView* view = nullptr;
  if (SUCCEEDED(context->GetActiveView(&view)) && view != nullptr) {
    RECT rc{};
    BOOL clipped = FALSE;
    if (caret_range != nullptr &&
        SUCCEEDED(view->GetTextExt(ec, caret_range, &rc, &clipped)) &&
        IsValidAnchorRect(rc)) {
      out_anchor_rect = rc;
      measured_caret_ = true;
    } else if (composition_ != nullptr && !measured_caret_) {
      // 已经定位过光标时，短暂的 TS_E_NOLAYOUT 沿用上次位置，避免退回组字起点。
      ITfRange* comp_range = nullptr;
      if (SUCCEEDED(composition_->GetRange(&comp_range)) &&
          comp_range != nullptr) {
        if (SUCCEEDED(view->GetTextExt(ec, comp_range, &rc, &clipped)) &&
            IsValidAnchorRect(rc)) {
          out_anchor_rect = rc;
        }
        comp_range->Release();
      }
    }
    view->Release();
  }
  if (caret_range != nullptr) {
    caret_range->Release();
  }
  if (ctx_comp != nullptr) ctx_comp->Release();
  if (insert_sel != nullptr) insert_sel->Release();
}

void TextService::WriteDetachedCommit(TfEditCookie ec,
                                      ITfContext* context,
                                      const protocol::SnapshotResponse& snap,
                                      ITfComposition* composition,
                                      const std::shared_ptr<bool>& closed) {
  if (context == nullptr || snap.commit_text.empty()) return;
  std::wstring text;
  transport::Utf8ToWide(snap.commit_text, text);
  bool written = false;
  ITfRange* range = nullptr;
  // 那段组字还在：文字写在它里面并结束它。插到旁边的话，随后排队的“清掉组字”会把它一起删掉。
  if (composition != nullptr && closed && !*closed && SUCCEEDED(composition->GetRange(&range)) &&
      range != nullptr) {
    written = SUCCEEDED(range->SetText(ec, 0, text.c_str(), static_cast<LONG>(text.size())));
    if (written) {
      composition->EndComposition(ec);
      *closed = true;
    }
  }
  if (!written) {
    if (range != nullptr) range->Release();
    range = nullptr;
    ITfInsertAtSelection* insert = nullptr;
    if (SUCCEEDED(context->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insert))) &&
        insert != nullptr) {
      written = SUCCEEDED(
          insert->InsertTextAtSelection(ec, 0, text.c_str(), static_cast<LONG>(text.size()), &range));
      insert->Release();
    }
  }
  if (written && range != nullptr) {
    range->Collapse(ec, TF_ANCHOR_END);
    TF_SELECTION sel{};
    sel.range = range;
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = FALSE;
    context->SetSelection(ec, 1, &sel);
  }
  if (range != nullptr) range->Release();
  if (!written) ipc_client_.NoteCommitFailed(snap.commit_id);
}

void TextService::ReadContextBeforeCursorInEditSession(
    TfEditCookie ec,
    ITfContext* context,
    std::string& out_utf8,
    bool& out_secure) {
  out_utf8.clear();
  out_secure = IsWin32PasswordFocus();
  if (out_secure || context == nullptr) {
    return;
  }

  TF_SELECTION sel{};
  ULONG fetched = 0;
  if (FAILED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel,
                                   &fetched)) ||
      fetched == 0 || sel.range == nullptr) {
    return;
  }

  if (RangeHasPasswordInputScope(ec, context, sel.range)) {
    out_secure = true;
    sel.range->Release();
    return;
  }

  ITfRange* before = nullptr;
  if (SUCCEEDED(sel.range->Clone(&before)) && before != nullptr) {
    before->Collapse(ec, TF_ANCHOR_START);
    LONG shifted = 0;
    before->ShiftStart(ec, -kContextReadChars, &shifted, nullptr);
    wchar_t buf[kContextReadChars + 1]{};
    ULONG got = 0;
    if (SUCCEEDED(before->GetText(ec, 0, buf, kContextReadChars, &got)) && got > 0) {
      transport::WideToUtf8(std::wstring_view(buf, got).substr(buf[0] >= 0xDC00 && buf[0] <= 0xDFFF ? 1 : 0), out_utf8);  // 起点切在代理对中间时丢掉孤立的后半，否则整段转换失败
    }
    before->Release();
  }
  sel.range->Release();
}

bool TextService::ReadFocusInfo(ITfContext* context,
                                std::string& out_before,
                                bool& out_secure) {
  out_before.clear();
  out_secure = IsWin32PasswordFocus();
  if (context == nullptr) {
    return false;
  }
  std::string before;
  bool secure = out_secure;
  auto* session = new (std::nothrow)
      ReadContextEditSession(this, context, before, secure);
  if (session == nullptr) {
    return false;
  }
  HRESULT hr_session = E_FAIL;
  const HRESULT hr = context->RequestEditSession(
      client_id_, session, TF_ES_SYNC | TF_ES_READ, &hr_session);
  session->Release();
  if (FAILED(hr) || FAILED(hr_session)) {
    return false;
  }
  out_before = std::move(before);
  out_secure = secure;
  return true;
}

void TextService::PushHostContext(ITfContext* context) {
  if (context == nullptr || !ipc_client_.IsConnected()) {
    return;
  }
  std::string before;
  bool secure = focus_secure_;
  if (!ReadFocusInfo(context, before, secure)) {
    return;
  }
  SetSecureFocus(secure);
  // Push host context OUTSIDE the TSF edit lock.
  ipc_client_.SetHostContext(secure ? 0 : kContextSourceTsf, secure,
                             secure ? std::string() : before);
}

void TextService::KeepUnfinishedInput(ITfContext* context) {
  protocol::SnapshotResponse keep;
  if (composition_ != nullptr) {
    // 音节之间的空格是显示用的，不是用户打的
    for (const char c : shown_preedit_) {
      if (c != ' ') keep.commit_text.push_back(c);
    }
  }
  ApplySnapshot(context, keep);
}

void TextService::RestoreServerSession(ITfContext* context, bool may_edit,
                                       bool sync_uncertain) {
  if (!ipc_client_.RestoreIfLost()) {
    if (sync_uncertain && menu_state_uncertain_ && ipc_client_.IsConnected()) {
      protocol::InputMenuStateResponse state{};
      if (ipc_client_.GetInputMenuState(state)) {
        menu_state_uncertain_ = false;
        if (state.has_session) {
          SyncMode(key_flow_.composing(), state.ascii_mode);
        }
      }
    }
    return;
  }
  menu_state_uncertain_ = false;
  protocol::SnapshotResponse snap;
  bool has_snap = false;
  if (!ipc_client_.TakeRebuilt(snap, has_snap)) {
    return;
  }
  LoadVoiceConfig();
  if (has_snap) {
    SyncMode(snap.composing, snap.ascii_mode);
    // 新会话没有输入串：我们仍显示的旧组合已经对不上了。
    if (!snap.composing && composition_ != nullptr) {
      if (may_edit) {
        KeepUnfinishedInput(context);
      } else {
        composition_orphaned_ = true;
      }
    }
  }
  if (!focus_secure_) {
    PushHostContext(context);
  }
}

// ===================================================================
// 光标换词
// ===================================================================

namespace {

constexpr UINT kSwapTimerMs = 20;
constexpr ULONGLONG kSwapDebounceMs = 80;    // 光标停下这么久才去查，按住方向键时不连发请求
constexpr ULONGLONG kSwapDeadlineMs = 2500;  // 后台请求最多等这么久
constexpr LONG kSwapReadBefore = 40;         // 光标前后各读多少个 UTF-16 单元
constexpr LONG kSwapReadAfter = 24;
constexpr ULONGLONG kSwapQuietAfterTypingMs = 400;  // 打字后这么久内的光标移动不触发换词

thread_local TextService* t_swap_owner = nullptr;

void CALLBACK SwapTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_swap_owner != nullptr) t_swap_owner->OnSwapTimer();
}

// 读取范围可能切开代理对：去掉开头、结尾不完整的那一半。
void NormalizeWindow(std::wstring& before, std::wstring& after) {
  if (!before.empty() && before.front() >= 0xDC00 && before.front() <= 0xDFFF) before.erase(0, 1);
  if (!after.empty() && after.back() >= 0xD800 && after.back() <= 0xDBFF) after.pop_back();
}

// caret 是空范围（光标）。读它前后的文字。
bool ReadAroundCaret(TfEditCookie ec, ITfRange* caret, std::wstring& before, std::wstring& after) {
  before.clear();
  after.clear();
  wchar_t buf[kSwapReadBefore];
  LONG moved = 0;
  ITfRange* r = nullptr;
  if (FAILED(caret->Clone(&r)) || r == nullptr) return false;
  r->Collapse(ec, TF_ANCHOR_START);
  if (SUCCEEDED(r->ShiftStart(ec, -kSwapReadBefore, &moved, nullptr)) && moved < 0) {
    ULONG got = 0;
    if (SUCCEEDED(r->GetText(ec, 0, buf, kSwapReadBefore, &got))) before.assign(buf, got);
  }
  r->Release();
  r = nullptr;
  if (FAILED(caret->Clone(&r)) || r == nullptr) return false;
  r->Collapse(ec, TF_ANCHOR_END);
  moved = 0;
  if (SUCCEEDED(r->ShiftEnd(ec, kSwapReadAfter, &moved, nullptr)) && moved > 0) {
    ULONG got = 0;
    if (SUCCEEDED(r->GetText(ec, 0, buf, kSwapReadAfter, &got))) after.assign(buf, got);
  }
  r->Release();
  return true;
}

// 当前选区必须是光标（空范围），读它两侧的文字。
bool ReadCaretWindow(TfEditCookie ec, ITfContext* context, std::wstring& before, std::wstring& after) {
  TF_SELECTION sel{};
  ULONG fetched = 0;
  if (FAILED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) ||
      fetched != 1 || sel.range == nullptr) {
    return false;
  }
  BOOL empty = FALSE;
  const bool ok = SUCCEEDED(sel.range->IsEmpty(ec, &empty)) && empty &&
                  ReadAroundCaret(ec, sel.range, before, after);
  sel.range->Release();
  return ok;
}

// 距光标 off 个 UTF-16 单元处的空范围（off 为负在光标前）。失败返回 nullptr，调用方释放。
ITfRange* RangeAtOffset(TfEditCookie ec, ITfRange* caret, LONG off) {
  ITfRange* r = nullptr;
  if (FAILED(caret->Clone(&r)) || r == nullptr) return nullptr;
  LONG moved = 0;
  if (off < 0) {
    if (FAILED(r->ShiftStart(ec, off, &moved, nullptr)) || moved != off) {
      r->Release();
      return nullptr;
    }
    r->Collapse(ec, TF_ANCHOR_START);
  } else if (off > 0) {
    if (FAILED(r->ShiftEnd(ec, off, &moved, nullptr)) || moved != off) {
      r->Release();
      return nullptr;
    }
    r->Collapse(ec, TF_ANCHOR_END);
  }
  return r;
}

}  // namespace

STDMETHODIMP TextService::OnEndEdit(ITfContext* context,
                                    TfEditCookie ec_read_only,
                                    ITfEditRecord* edit_record) {
  try {
    if (context == nullptr || edit_record == nullptr) return S_OK;
    BOOL selection_changed = FALSE;
    edit_record->GetSelectionStatus(&selection_changed);
    bool text_changed = false;
    IEnumTfRanges* updates = nullptr;
    if (SUCCEEDED(edit_record->GetTextAndPropertyUpdates(TF_GTP_INCL_TEXT, nullptr, 0, &updates)) &&
        updates != nullptr) {
      ITfRange* r = nullptr;
      ULONG fetched = 0;
      if (updates->Next(1, &r, &fetched) == S_OK && fetched == 1 && r != nullptr) {
        text_changed = true;
        r->Release();
      }
      updates->Release();
    }
    // 上文跟踪与光标换词开关无关：只读、不做 IPC，推送留给去抖定时器。
    try {
      TrackHostEdit(context, ec_read_only, text_changed, selection_changed != FALSE);
    } catch (...) {
    }
    if (!IsCursorSwapEnabled()) {
      if (swap_state_ != SwapState::kIdle) CancelSwap();
      return S_OK;
    }
    // 打字、上屏、替换、宿主自己改字都带文字更新；只有选区变了才是用户移动了光标。
    if (text_changed || !selection_changed || composition_ != nullptr || key_flow_.composing()) {
      if (swap_state_ != SwapState::kIdle) CancelSwap();
      return S_OK;
    }
    // 打字带来的光标移动不算“用户把光标移过去”。Chromium 系宿主把改字和移光标分成两次编辑
    // 通知，后一次只有选区变化；不挡的话，每上屏一个词都会给后面的字弹出换词候选。
    if (GetTickCount64() - last_typing_ms_ < kSwapQuietAfterTypingMs) {
      if (swap_state_ != SwapState::kIdle) CancelSwap();
      return S_OK;
    }
    if (focus_secure_ || IsKeyboardDisabled(context)) {
      return S_OK;
    }
    BeginSwap(context, ec_read_only);
    return S_OK;
  } catch (...) {
    return S_OK;
  }
}

void TextService::BeginSwap(ITfContext* context, TfEditCookie ec) {
  // 组字中（包括在句子中间打字）不换词：光标换词只给“没在打字、光标停在已有文字上”的情形
  if (IsComposingForSwap()) {
    CancelSwap();
    return;
  }
  std::wstring before, after;
  if (!ReadCaretWindow(ec, context, before, after)) {
    CancelSwap();
    return;
  }
  NormalizeWindow(before, after);
  std::vector<char32_t> all = ToScalars(before);
  const size_t cursor = all.size();
  const std::vector<char32_t> tail = ToScalars(after);
  const bool han = (cursor > 0 && IsHan(all[cursor - 1])) || (!tail.empty() && IsHan(tail.front()));
  all.insert(all.end(), tail.begin(), tail.end());
  CancelSwap();  // 作废上一次的请求和候选
  if (!han) return;

  auto job = std::make_shared<SwapJob>();
  job->text = ScalarsToUtf8(all);
  job->cursor = static_cast<uint32_t>(cursor);
  swap_job_ = std::move(job);
  swap_scalars_ = std::move(all);
  swap_cursor_cp_ = cursor;
  swap_before_ = std::move(before);
  swap_after_ = std::move(after);
  swap_context_ = context;
  swap_context_->AddRef();
  swap_state_ = SwapState::kDebounce;
  swap_due_ms_ = GetTickCount64() + kSwapDebounceMs;
  StartSwapTimer();
}

bool TextService::IsComposingForSwap() const noexcept {
  return composition_ != nullptr || key_flow_.composing();
}

void TextService::NoteShiftPress(UINT vk, LPARAM lparam) noexcept {
  const bool repeat = ((static_cast<ULONG_PTR>(lparam) >> 30) & 1) != 0;
  if (repeat || (vk != VK_SHIFT && vk != VK_LSHIFT && vk != VK_RSHIFT)) return;
  MouseUsedSinceLastCheck();  // 清掉按 Shift 之前的点击；还按着的键松开 Shift 时会再查到
  key_flow_.OnShiftPressed(GetTickCount64());
}

void TextService::NoteCtrlPress(const KeyStateInput& ks, LPARAM lparam) noexcept {
  if (!ipc_client_.ctrl_switch() && !ctrl_tap_.pending()) return;
  const bool repeat = ((static_cast<ULONG_PTR>(lparam) >> 30) & 1) != 0;
  if (!ctrl_tap_.OnKeyDown(ks, repeat, GetTickCount64())) return;
  MouseUsedSinceLastCheck();  // 清掉之前的点击
  InputWatch::Start();
}

void TextService::NoteTypingKey(UINT vk) noexcept {
  if (KeyFlow::IsModifierKey(vk)) return;
  switch (vk) {
    // 移动光标的键：用户正是靠它们把光标挪到要换的字上
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
    case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
      return;
    default:
      last_typing_ms_ = GetTickCount64();
  }
}

// ===================================================================
// 宿主上文跟踪
//
// 空闲时退格、方向键、点击等编辑不经过服务，核心手里的上文会过时。这里分两步：
// 1. 感知到编辑就记下（IpcSessionClient::NoteHostEdit），只在内存里记净退格数或“无法推算”。
//    下一次按键、命令或推送上文前合成一条命令发出（至多一次往返），核心因此不会再用过时的快照。
//    新编辑让更早读到、还没发出的上文作废。
// 2. 重读光标前文字放在编辑通知里做（只读），推送交给 80ms 去抖定时器，不在 TSF 回调里
//    走命名管道。按住退格时只在停下后推送一次。
// ===================================================================

namespace {

constexpr UINT kContextDebounceMs = 80;

thread_local TextService* t_ctx_owner = nullptr;

void CALLBACK ContextTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_ctx_owner != nullptr) t_ctx_owner->OnContextTimer();
}

// 英文按键隔这么久没报过，就在处理这个键之前先问一次服务；否则等一秒合成一次报
constexpr ULONGLONG kEnglishAskMs = 5000;
constexpr UINT kEnglishReportMs = 1000;
// 有的应用换焦点时会连着换几次，等它停下来
constexpr UINT kHintSettleMs = 250;

thread_local TextService* t_english_owner = nullptr;

void CALLBACK EnglishTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_english_owner != nullptr) t_english_owner->OnEnglishTimer();
}

thread_local TextService* t_hint_owner = nullptr;

void CALLBACK HintTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_hint_owner != nullptr) t_hint_owner->OnHintTimer();
}

thread_local TextService* t_refresh_owner = nullptr;

void CALLBACK RefreshTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_refresh_owner != nullptr) t_refresh_owner->OnRefreshTimer();
}

// 交给应用的按键对光标前文字的影响。0 表示不改文字也不动光标。
// maybe_selection：可能有非空选区（已知非空，或可读宿主里没读到），此时退格、Delete 删的可能是选区。
int32_t PassthroughEditKind(const KeyStateInput& ks, bool maybe_selection) {
  const bool chord = ks.ctrl || ks.alt || ks.win;
  switch (ks.vk) {
    case VK_BACK:
      if (maybe_selection || ks.alt || ks.win) return kHostEditOther;  // Alt+退格是撤销
      return ks.ctrl ? kHostEditWord : kHostEditBackspace;
    case VK_DELETE:
      if (chord || ks.shift) return kHostEditOther;  // Shift+Delete 是剪切
      return maybe_selection ? kHostEditOther : kHostEditDelete;
    case 'C':
    case VK_INSERT:
      // 复制不改文字；Shift+Insert 是粘贴，Insert 切换改写模式，都按无法推算处理
      if (ks.ctrl && !ks.alt && !ks.shift && !ks.win) return 0;
      break;
    case VK_ESCAPE:
    case VK_NUMLOCK:
    case VK_SCROLL:
    case VK_PAUSE:
    case VK_SNAPSHOT:
    case VK_APPS:
      return 0;
    default:
      break;
  }
  if (ks.vk >= VK_F1 && ks.vk <= VK_F24) return 0;
  if (ks.vk >= VK_BROWSER_BACK && ks.vk <= VK_LAUNCH_APP2) return 0;  // 媒体、浏览器键
  return kHostEditOther;
}

}  // namespace

void TextService::NotePassthroughKey(const KeyStateInput& ks, LPARAM lparam, bool counted) {
  if (KeyFlow::IsModifierKey(ks.vk) || IsComposingForSwap() || !ipc_client_.IsConnected()) {
    return;
  }
  // TSF 可能为同一条按键消息多次调用 OnTestKeyDown，也可能随后再调 OnKeyDown。
  const LONG t = GetMessageTime();
  if (ks.vk == noted_vk_ && lparam == noted_lparam_ && t == noted_time_) {
    return;
  }
  noted_vk_ = ks.vk;
  noted_lparam_ = lparam;
  noted_time_ = t;
  const bool maybe_selection = host_readable_ && !(host_sel_known_ && host_collapsed_);
  const int32_t kind = PassthroughEditKind(ks, maybe_selection);
  if (kind == 0) {
    return;
  }
  // 核心收到 Ctrl+退格时已撤回一次，再报会连前一个词的学习也撤回。其余编辑重复报没有影响。
  if (!(counted && kind == kHostEditWord)) ipc_client_.NoteHostEdit(kind);
  ScheduleContextFlush();
}

void TextService::TrackHostEdit(ITfContext* context,
                                TfEditCookie ec,
                                bool text_changed,
                                bool selection_changed) {
  if (!text_changed && !selection_changed) {
    return;
  }
  // 组字时宿主里的变化是输入法自己的组合，上屏后会推送上文。
  if (focus_secure_ || !ipc_client_.IsConnected() ||
      IsComposingForSwap() || IsKeyboardDisabled(context)) {
    return;
  }
  bool sel_known = false;
  bool collapsed = true;
  TF_SELECTION sel{};
  ULONG fetched = 0;
  if (SUCCEEDED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
      fetched == 1 && sel.range != nullptr) {
    BOOL empty = FALSE;
    if (SUCCEEDED(sel.range->IsEmpty(ec, &empty))) {
      sel_known = true;
      collapsed = empty != FALSE;
    }
    sel.range->Release();
  }
  host_sel_known_ = sel_known;
  host_collapsed_ = collapsed;
  if (sel_known) host_readable_ = true;

  // 刚打过字或刚上屏：变化是按键带来的，按键时已经记过（上屏则本就是会话历史）。
  // 否则是点击、宿主自动补全等，核心无法推算。
  const ULONGLONG now = GetTickCount64();
  const ULONGLONG recent = (std::max)(last_typing_ms_, last_own_edit_ms_);
  if (now - recent >= kSwapQuietAfterTypingMs) {
    ipc_client_.NoteHostEdit(kHostEditOther);
  }
  if (sel_known) {
    std::string before;
    bool secure = false;
    ReadContextBeforeCursorInEditSession(ec, context, before, secure);
    if (secure) {
      SetSecureFocus(true);
      ipc_client_.SetPendingHostContext(0, true, std::string());
    } else {
      ipc_client_.SetPendingHostContext(kContextSourceTsf, false, std::move(before));
    }
  }
  ScheduleContextFlush();
}

void TextService::ScheduleContextFlush() noexcept {
  if (ctx_timer_ != 0) {
    KillTimer(nullptr, ctx_timer_);
    ctx_timer_ = 0;
  }
  t_ctx_owner = this;
  ctx_timer_ = SetTimer(nullptr, 0, kContextDebounceMs, ContextTimerProc);
  // 定时器建不起来也不要紧：记下的编辑会在下一次按键前发出。
}

void TextService::StopContextTimer() noexcept {
  if (ctx_timer_ != 0) {
    KillTimer(nullptr, ctx_timer_);
    ctx_timer_ = 0;
  }
  if (t_ctx_owner == this) t_ctx_owner = nullptr;
}

void TextService::OnContextTimer() {
  StopContextTimer();
  try {
    ipc_client_.FlushPending();
  } catch (...) {
  }
}

void TextService::ResetHostTracking() noexcept {
  StopContextTimer();
  host_sel_known_ = false;
  host_collapsed_ = true;
  host_readable_ = false;
  noted_vk_ = 0;
  noted_lparam_ = 0;
  noted_time_ = 0;
}

void TextService::NoteEnglishKey() {
  if (!ipc_client_.english_idle_revert() || !key_flow_.ascii_mode() || key_flow_.composing() ||
      composition_ != nullptr || !ipc_client_.IsConnected()) {
    return;
  }
  const ULONGLONG now = GetTickCount64();
  const bool ask = now - english_key_ms_ >= kEnglishAskMs;
  english_key_ms_ = now;
  if (ask) {
    StopEnglishTimer();
    protocol::SnapshotResponse snap;
    if (ipc_client_.NoteEnglishKey(0, snap)) SyncMode(false, snap.ascii_mode);
  } else if (english_timer_ == 0) {
    t_english_owner = this;
    english_timer_ = SetTimer(nullptr, 0, kEnglishReportMs, EnglishTimerProc);
  }
}

void TextService::OnEnglishTimer() {
  try {
    StopEnglishTimer();
    if (key_flow_.composing() || composition_ != nullptr || !key_flow_.ascii_mode()) return;
    protocol::SnapshotResponse snap;
    if (ipc_client_.NoteEnglishKey(static_cast<uint32_t>(GetTickCount64() - english_key_ms_), snap)) {
      SyncMode(false, snap.ascii_mode);
    }
  } catch (...) {
  }
}

void TextService::StopEnglishTimer() noexcept {
  if (english_timer_ != 0) {
    KillTimer(nullptr, english_timer_);
    english_timer_ = 0;
  }
  if (t_english_owner == this) t_english_owner = nullptr;
}

void TextService::StartHintTimer() noexcept {
  StopHintTimer();
  t_hint_owner = this;
  hint_timer_ = SetTimer(nullptr, 0, kHintSettleMs, HintTimerProc);
}

void TextService::StopHintTimer() noexcept {
  if (hint_timer_ != 0) {
    KillTimer(nullptr, hint_timer_);
    hint_timer_ = 0;
  }
  if (t_hint_owner == this) t_hint_owner = nullptr;
}

void TextService::OnHintTimer() {
  try {
    StopHintTimer();
    if (thread_mgr_ == nullptr || !key_flow_.ascii_mode() ||
        IsComposingForSwap() || candidate_window_.Showing()) {
      return;
    }
    ITfDocumentMgr* dim = nullptr;
    if (FAILED(thread_mgr_->GetFocus(&dim)) || dim == nullptr) return;
    ITfContext* context = nullptr;
    const HRESULT hr = dim->GetTop(&context);
    dim->Release();
    if (FAILED(hr) || context == nullptr) return;
    // 不能打字的地方、密码框不提示；光标位置不可用时也不提示，不退到窗口中央
    TF_STATUS status{};
    const bool read_only = SUCCEEDED(context->GetStatus(&status)) && (status.dwDynamicFlags & TF_SD_READONLY) != 0;
    RECT anchor{};
    RECT host{};
    const bool ready = !read_only && !IsKeyboardDisabled(context) && !IsSecureFocus(context) &&
                       (QueryCaretAnchor(context, anchor) || FallbackCaretRect(anchor)) &&
                       HostWindowRect(host) && IsUsableToastAnchor(anchor, host);
    context->Release();
    if (!ready) return;
    protocol::SnapshotResponse snap;
    if (!ipc_client_.ClaimFocusHint(snap)) return;
    SyncMode(false, snap.ascii_mode);
    if (snap.handled) candidate_window_.ShowModeToast(/*ascii_mode=*/true, anchor, /*has_anchor=*/true);
  } catch (...) {
  }
}

void TextService::StartRefreshTimer() noexcept {
  refresh_until_ms_ = GetTickCount64() + kRefreshGiveUpMs;
  t_refresh_owner = this;
  if (refresh_timer_ == 0) refresh_timer_ = SetTimer(nullptr, 0, kRefreshPollMs, RefreshTimerProc);
}

void TextService::StopRefreshTimer() noexcept {
  if (refresh_timer_ != 0) {
    KillTimer(nullptr, refresh_timer_);
    refresh_timer_ = 0;
  }
  if (t_refresh_owner == this) t_refresh_owner = nullptr;
}

// 服务没法主动通知 TIP，停手后隔一会儿问一次有没有补排好的候选。没有时服务立即答复，不经过模型。
void TextService::OnRefreshTimer() {
  try {
    if (!active_ || composition_ == nullptr || composition_orphaned_ || !key_flow_.composing() ||
        GetTickCount64() > refresh_until_ms_) {
      StopRefreshTimer();
      return;
    }
    protocol::SnapshotResponse snap;
    const DWORD from = GetTickCount();
    const bool sent = ipc_client_.RefreshCandidates(snap);
    key_lag_.Busy(from, GetTickCount());
    if (!sent) {
      StopRefreshTimer();  // 断线由下一个键处理
      return;
    }
    if (!snap.handled || !snap.composing || !snap.commit_text.empty()) return;
    refresh_until_ms_ = GetTickCount64() + kRefreshGiveUpMs;  // 这次也可能没等到模型，再等等
    if (snap.preedit == shown_preedit_) {
      UpdateCandidateWindow(snap, RECT{});  // 只有候选变了，不碰应用里的文字
    } else {
      const ComRef<ITfContext> ctx(composition_context_);
      ApplySnapshot(ctx.get(), snap);
    }
  } catch (...) {
    StopRefreshTimer();
  }
}

void TextService::CancelSwap() noexcept {
  const bool was_shown = swap_state_ == SwapState::kShown;
  if (swap_job_) {
    swap_job_->abandoned.store(true);
    swap_job_.reset();
  }
  swap_state_ = SwapState::kIdle;
  StopSwapTimer();
  swap_options_.clear();
  swap_scalars_.clear();
  swap_before_.clear();
  swap_after_.clear();
  swap_cursor_cp_ = 0;
  if (swap_context_ != nullptr) {
    swap_context_->Release();
    swap_context_ = nullptr;
  }
  // 只收起光标换词自己显示的候选窗，不动打字时的候选窗。
  if (was_shown) candidate_window_.Hide();
}

void TextService::StartSwapTimer() noexcept {
  if (swap_timer_ != 0) return;
  t_swap_owner = this;
  swap_timer_ = SetTimer(nullptr, 0, kSwapTimerMs, SwapTimerProc);
}

void TextService::StopSwapTimer() noexcept {
  if (swap_timer_ != 0) {
    KillTimer(nullptr, swap_timer_);
    swap_timer_ = 0;
  }
  if (t_swap_owner == this) t_swap_owner = nullptr;
}

void TextService::OnSwapTimer() {
  try {
    const ULONGLONG now = GetTickCount64();
    if (swap_state_ == SwapState::kDebounce) {
      if (IsComposingForSwap()) {
        CancelSwap();
        return;
      }
      if (now < swap_due_ms_) return;
      if (!swap_job_ || !StartSwapJob(swap_job_)) {
        CancelSwap();
        return;
      }
      swap_state_ = SwapState::kRunning;
      swap_deadline_ms_ = now + kSwapDeadlineMs;
      return;
    }
    if (swap_state_ == SwapState::kRunning) {
      if (IsComposingForSwap()) {  // 查的时候开始打字了：结果作废
        CancelSwap();
        return;
      }
      if (swap_job_ && swap_job_->done.load()) {
        std::vector<SwapOption> options;
        if (swap_job_->ok) options = ParseSwapLines(swap_job_->lines);
        // 范围不能超出请求文字
        const size_t limit = swap_scalars_.size();
        options.erase(std::remove_if(options.begin(), options.end(),
                                     [limit](const SwapOption& o) {
                                       return static_cast<size_t>(o.end) > limit;
                                     }),
                      options.end());
        if (options.size() > 9) options.resize(9);  // 只有 1～9 键可选
        if (options.empty()) {
          CancelSwap();
          return;
        }
        swap_options_ = std::move(options);
        ShowSwapOffer();
        return;
      }
      if (now > swap_deadline_ms_) CancelSwap();
      return;
    }
    StopSwapTimer();
  } catch (...) {
    CancelSwap();
  }
}

void TextService::ShowSwapOffer() {
  ITfContext* context = swap_context_;
  if (context == nullptr || swap_options_.empty() || IsComposingForSwap()) {
    CancelSwap();
    return;
  }
  // 显示前再读一次：光标没动、文字没变才显示，否则这些候选已经过时。
  std::wstring before, after;
  bool read_ok = false;
  auto* session = new (std::nothrow) LambdaEditSession(
      [&](TfEditCookie ec) { read_ok = ReadCaretWindow(ec, context, before, after); });
  if (session == nullptr) {
    CancelSwap();
    return;
  }
  HRESULT session_hr = E_FAIL;
  const HRESULT hr = context->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READ, &session_hr);
  session->Release();
  NormalizeWindow(before, after);
  if (FAILED(hr) || FAILED(session_hr) || !read_ok || before != swap_before_ || after != swap_after_) {
    CancelSwap();
    return;
  }

  // 候选主文字是新词，注释（小字号、灰色，与普通候选的注释同一套样式）是它替换掉的原文。
  protocol::SnapshotResponse snap;
  snap.composing = false;
  snap.highlighted = 0;
  snap.is_last_page = true;
  snap.page_size = static_cast<uint32_t>(swap_options_.size());
  for (size_t i = 0; i < swap_options_.size(); ++i) {
    const SwapOption& o = swap_options_[i];
    protocol::CandidateItem item;
    item.text = o.text;
    item.label = std::to_string(i + 1);
    std::vector<char32_t> orig(swap_scalars_.begin() + o.start, swap_scalars_.begin() + o.end);
    item.comment = ScalarsToUtf8(orig);
    snap.candidates.push_back(std::move(item));
  }

  RECT anchor{};
  bool has_anchor = false;
  if (QueryCaretAnchor(context, anchor)) {
    has_anchor = true;
  } else if (FallbackCaretRect(anchor)) {
    has_anchor = true;
  }
  if (!has_anchor && !has_valid_anchor_) {
    CancelSwap();  // 没有可靠的位置，不把候选窗放到屏幕角落
    return;
  }
  if (!has_anchor) anchor = last_valid_anchor_rect_;
  candidate_window_.Update(snap, anchor, true);
  swap_state_ = SwapState::kShown;
  StopSwapTimer();
}

bool TextService::ChooseSwapOffer(ITfContext* context, size_t index) {
  if (context == nullptr || index >= swap_options_.size()) {
    CancelSwap();
    return false;
  }
  const SwapOption opt = swap_options_[index];
  const std::vector<char32_t> scalars = swap_scalars_;
  const size_t cursor = swap_cursor_cp_;
  const std::wstring want_before = swap_before_;
  const std::wstring want_after = swap_after_;
  CancelSwap();  // 先收起候选窗：无论替换成败，这一轮都结束

  if (static_cast<size_t>(opt.end) > scalars.size() || opt.start < 0 || opt.start >= opt.end) return false;
  // 相对光标的 UTF-16 偏移（光标前为负）。
  auto offset = [&](size_t p) -> LONG {
    return p <= cursor ? -static_cast<LONG>(Utf16Units(scalars, p, cursor))
                       : static_cast<LONG>(Utf16Units(scalars, cursor, p));
  };
  const LONG off_start = offset(static_cast<size_t>(opt.start));
  const LONG off_end = offset(static_cast<size_t>(opt.end));
  const std::wstring original = ScalarsToWide(scalars, static_cast<size_t>(opt.start), static_cast<size_t>(opt.end));
  const std::wstring replacement = Utf8ToWideStr(opt.text);
  if (replacement.empty() || original.empty() || original.size() >= 30) return false;

  // 在编辑会话里找出要换掉的原文。光标必须还在原处、两侧文字与列出候选时一致，否则什么也不改。
  auto locate = [&](TfEditCookie ec) -> ITfRange* {
    TF_SELECTION sel{};
    ULONG fetched = 0;
    if (FAILED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) ||
        fetched != 1 || sel.range == nullptr) {
      return nullptr;
    }
    ITfRange* caret = sel.range;
    ITfRange* found = nullptr;
    BOOL empty = FALSE;
    std::wstring before, after;
    if (SUCCEEDED(caret->IsEmpty(ec, &empty)) && empty && ReadAroundCaret(ec, caret, before, after)) {
      NormalizeWindow(before, after);
      if (before == want_before && after == want_after) {
        ITfRange* range = RangeAtOffset(ec, caret, off_start);
        ITfRange* range_end = RangeAtOffset(ec, caret, off_end);
        if (range != nullptr && range_end != nullptr &&
            SUCCEEDED(range->ShiftEndToRange(ec, range_end, TF_ANCHOR_END))) {
          found = range;
          range = nullptr;
        }
        if (range != nullptr) range->Release();
        if (range_end != nullptr) range_end->Release();
      }
    }
    caret->Release();
    return found;
  };
  last_typing_ms_ = GetTickCount64();  // 替换带来的光标移动不再弹换词候选
  if (!ReplaceExistingText(context, client_id_, locate, original, replacement)) return false;
  ipc_client_.NoteHostEdit(kHostEditOther);  // 改的是光标附近的已有文字，核心推算不出来
  PushHostContext(context);  // 替换后更新给 AI 的上文
  return true;
}

void TextService::AdviseLayoutSink(ITfContext* context) {
  UnadviseLayoutSink();
  if (context == nullptr) return;
  ITfSource* src = nullptr;
  if (SUCCEEDED(context->QueryInterface(IID_ITfSource,
                                        reinterpret_cast<void**>(&src))) &&
      src != nullptr) {
    if (SUCCEEDED(src->AdviseSink(IID_ITfTextLayoutSink,
                                  static_cast<ITfTextLayoutSink*>(this),
                                  &layout_sink_cookie_))) {
      layout_context_ = context;
      layout_context_->AddRef();
      // 光标换词要知道“只有选区变了”：同一个上下文上再挂文本编辑事件。
      if (FAILED(src->AdviseSink(IID_ITfTextEditSink,
                                 static_cast<ITfTextEditSink*>(this),
                                 &edit_sink_cookie_))) {
        edit_sink_cookie_ = TF_INVALID_COOKIE;
      }
    }
    src->Release();
  }
}

void TextService::UnadviseLayoutSink() {
  if (layout_context_ != nullptr) {
    if (layout_sink_cookie_ != TF_INVALID_COOKIE) {
      ITfSource* src = nullptr;
      if (SUCCEEDED(layout_context_->QueryInterface(
              IID_ITfSource, reinterpret_cast<void**>(&src))) &&
          src != nullptr) {
        src->UnadviseSink(layout_sink_cookie_);
        src->Release();
      }
      layout_sink_cookie_ = TF_INVALID_COOKIE;
      if (edit_sink_cookie_ != TF_INVALID_COOKIE) {
        ITfSource* esrc = nullptr;
        if (SUCCEEDED(layout_context_->QueryInterface(
                IID_ITfSource, reinterpret_cast<void**>(&esrc))) &&
            esrc != nullptr) {
          esrc->UnadviseSink(edit_sink_cookie_);
          esrc->Release();
        }
        edit_sink_cookie_ = TF_INVALID_COOKIE;
      }
    }
    layout_context_->Release();
    layout_context_ = nullptr;
  }
}

bool TextService::IsValidAnchorRect(const RECT& rc) noexcept {
  if (rc.left == 0 && rc.top == 0 && rc.right == 0 && rc.bottom == 0) {
    return false;
  }
  return rc.right >= rc.left && rc.bottom >= rc.top;
}

bool TextService::FallbackCaretRect(RECT& out_rect) noexcept {
  GUITHREADINFO gti{};
  gti.cbSize = sizeof(gti);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) && gti.hwndCaret != nullptr) {
    RECT rc = gti.rcCaret;
    POINT tl{rc.left, rc.top};
    POINT br{rc.right, rc.bottom};
    if (ClientToScreen(gti.hwndCaret, &tl) && ClientToScreen(gti.hwndCaret, &br)) {
      RECT screen_rc{tl.x, tl.y, br.x, br.y};
      if (IsValidAnchorRect(screen_rc)) {
        out_rect = screen_rc;
        return true;
      }
    }
  }
  return false;
}

bool TextService::QueryCaretAnchor(ITfContext* context, RECT& out_rect) {
  out_rect = RECT{};
  if (context == nullptr) return false;

  class CaretQuerySession final : public ITfEditSession {
   public:
    CaretQuerySession(ITfContext* ctx, RECT& out_rc, bool& ok)
        : ctx_(ctx), out_rc_(out_rc), ok_(ok) {
      if (ctx_) ctx_->AddRef();
    }
    ~CaretQuerySession() {
      if (ctx_) ctx_->Release();
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
      if (!ppv) return E_POINTER;
      if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
        *ppv = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override {
      return ref_.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    STDMETHODIMP_(ULONG) Release() override {
      const ULONG r = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
      if (r == 0) delete this;
      return r;
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
      if (ctx_ == nullptr) return S_OK;
      TF_SELECTION sel{};
      ULONG fetched = 0;
      if (FAILED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) ||
          fetched == 0 || sel.range == nullptr) {
        return S_OK;
      }
      ITfContextView* view = nullptr;
      if (SUCCEEDED(ctx_->GetActiveView(&view)) && view != nullptr) {
        RECT rc{};
        BOOL clipped = FALSE;
        if (SUCCEEDED(view->GetTextExt(ec, sel.range, &rc, &clipped)) &&
            TextService::IsValidAnchorRect(rc)) {
          out_rc_ = rc;
          ok_ = true;
        }
        view->Release();
      }
      sel.range->Release();
      return S_OK;
    }
   private:
    std::atomic<ULONG> ref_{1};
    EditSessionToken token_;
    ITfContext* ctx_;
    RECT& out_rc_;
    bool& ok_;
  };

  bool ok = false;
  auto* session = new (std::nothrow) CaretQuerySession(context, out_rect, ok);
  if (session == nullptr) return false;
  HRESULT hr_session = S_OK;
  context->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READ,
                              &hr_session);
  session->Release();
  return ok;
}

STDMETHODIMP TextService::OnLayoutChange(ITfContext* context,
                                         TfLayoutCode lcode,
                                         ITfContextView* view) {
  if (lcode != TF_LC_CHANGE || context == nullptr || view == nullptr ||
      composition_ == nullptr) {
    return S_OK;
  }
  try {
    auto* session = new (std::nothrow) RepositionEditSession(this, context, view);
    if (session != nullptr) {
      HRESULT hr_session = S_OK;
      context->RequestEditSession(client_id_, session,
                                  TF_ES_ASYNCDONTCARE | TF_ES_READ, &hr_session);
      session->Release();
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

void TextService::RepositionInEditSession(TfEditCookie ec,
                                          ITfContext* context,
                                          ITfContextView* view) {
  if (!context || context != composition_context_ || !view || !composition_) return;
  ITfRange* range = nullptr;
  if (FAILED(composition_->GetRange(&range)) || !range) return;
  // 按键路径定位到光标；布局回调若直接用整段组字的左沿，窗口会左右跳。
  RECT rc{};
  BOOL clipped = FALSE;
  bool located = false;
  ITfRange* caret = nullptr;
  if (SUCCEEDED(range->Clone(&caret)) && caret) {
    LONG shifted = 0;
    located = SUCCEEDED(caret->Collapse(ec, TF_ANCHOR_START)) &&
              SUCCEEDED(caret->ShiftStart(ec, composition_caret_offset_, &shifted, nullptr)) &&
              shifted == composition_caret_offset_ &&
              SUCCEEDED(caret->Collapse(ec, TF_ANCHOR_START)) &&
              SUCCEEDED(view->GetTextExt(ec, caret, &rc, &clipped)) &&
              IsValidAnchorRect(rc);
    caret->Release();
  }
  if (located) measured_caret_ = true;
  if (located || (!measured_caret_ && SUCCEEDED(view->GetTextExt(ec, range, &rc, &clipped)) &&
                  IsValidAnchorRect(rc))) {
    last_valid_anchor_rect_ = rc;
    has_valid_anchor_ = true;
    candidate_window_.Reposition(rc);
  }
  range->Release();
}

void TextService::ApplySnapshot(ITfContext* context,
                                const protocol::SnapshotResponse& snap) {
  if (context == nullptr) {
    ipc_client_.NoteCommitFailed(snap.commit_id);
    UpdateCandidateWindow(snap, RECT{});
    return;
  }
  // 编辑会话的结果放在共享状态里：同步执行时由这里更新候选窗；宿主拿着文档锁、
  // 同步请求被拒（TF_E_SYNCHRONOUS）时改为异步，由会话执行时自己更新候选窗。
  // 以前忽略返回值，选词上屏的字会直接丢掉。
  struct Shared {
    RECT anchor{};
    bool done = false;
    bool update_ui_in_session = false;
  };
  auto shared = std::make_shared<Shared>();
  TextService* const me = this;
  auto make_session = [&]() {
    return new (std::nothrow) LambdaEditSession(
        [self = ComRef<TextService>(me), ctx = ComRef<ITfContext>(context),
         comp = ComRef<ITfComposition>(composition_), closed = composition_closed_,
         snap, shared](TfEditCookie ec) {
          TextService* const s = self.get();
          // 排队期间内核停用了，或焦点切走时已放掉那段组字
          if (!s->active_ || (comp.get() != nullptr && closed && !*closed && s->composition_ != comp.get())) {
            s->WriteDetachedCommit(ec, ctx.get(), snap, comp.get(), closed);
            shared->done = true;
            return;
          }
          self.get()->ApplySnapshotInEditSession(ec, ctx.get(), snap,
                                                 shared->anchor);
          shared->done = true;
          if (shared->update_ui_in_session) {
            self.get()->UpdateCandidateWindow(snap, shared->anchor);
          }
        });
  };

  HRESULT hr = E_OUTOFMEMORY;
  if (auto* session = make_session()) {
    HRESULT hr_session = S_OK;
    hr = context->RequestEditSession(client_id_, session,
                                     TF_ES_SYNC | TF_ES_READWRITE, &hr_session);
    session->Release();
  }
  if (SUCCEEDED(hr) && shared->done) {
    UpdateCandidateWindow(snap, shared->anchor);
    return;
  }

  shared->update_ui_in_session = true;
  HRESULT hr_queued = S_OK;
  if (auto* session = make_session()) {
    hr = context->RequestEditSession(client_id_, session,
                                     TF_ES_ASYNC | TF_ES_READWRITE, &hr_queued);
    session->Release();
  }
  if (FAILED(hr) || FAILED(hr_queued)) {
    ipc_client_.NoteCommitFailed(snap.commit_id);
    // 连异步都排不进去：至少别让候选窗停在旧内容上。
    candidate_window_.Hide();
  }
}

void TextService::UpdateCandidateWindow(const protocol::SnapshotResponse& snap,
                                        RECT anchor_rect) {
  // 打字的候选窗与光标换词共用一个窗口：开始打字就作废换词，不让它盖掉打字的候选。
  if (swap_state_ != SwapState::kIdle) CancelSwap();
  if (focus_secure_ ||
      (snap.candidates.empty() && snap.preedit.empty())) {
    candidate_window_.Hide();
    return;
  }
  bool has_anchor = true;
  if (IsValidAnchorRect(anchor_rect)) {
    last_valid_anchor_rect_ = anchor_rect;
    has_valid_anchor_ = true;
  } else if (has_valid_anchor_) {
    anchor_rect = last_valid_anchor_rect_;
  } else if (FallbackCaretRect(anchor_rect)) {
    last_valid_anchor_rect_ = anchor_rect;
    has_valid_anchor_ = true;
  } else {
    // No position yet (Chromium before layout): OnLayoutChange shows it.
    has_anchor = false;
  }
  candidate_window_.Update(snap, anchor_rect, has_anchor);
}

void TextService::DropCompositionRef() noexcept {
  composition_caret_offset_ = 0;
  measured_caret_ = false;
  composition_orphaned_ = false;
  composition_closed_.reset();
  shown_preedit_.clear();
  catching_up_ = false;
  StopRefreshTimer();
  if (composition_ != nullptr) {
    composition_->Release();
    composition_ = nullptr;
  }
  if (composition_context_ != nullptr) {
    composition_context_->Release();
    composition_context_ = nullptr;
  }
}

void TextService::EndCompositionIfAny() {
  if (composition_ == nullptr) {
    DropCompositionRef();
    return;
  }
  ITfContext* ctx = composition_context_;
  if (ctx != nullptr && client_id_ != TF_CLIENTID_NULL) {
    // 必须用组合所在上下文的编辑会话；宿主可能不允许同步，交给 TSF 决定时机。
    ITfComposition* const comp_raw = composition_;
    auto* session = new (std::nothrow) LambdaEditSession(
        [comp = ComRef<ITfComposition>(comp_raw), closed = composition_closed_](TfEditCookie ec) {
          if (closed && *closed) return;  // 前面排队的写入已经用掉并结束了它
          ITfRange* range = nullptr;
          if (SUCCEEDED(comp.get()->GetRange(&range)) && range != nullptr) {
            range->SetText(ec, 0, L"", 0);
            range->Release();
          }
          comp.get()->EndComposition(ec);
          if (closed) *closed = true;
        });
    if (session != nullptr) {
      HRESULT hr_session = S_OK;
      ctx->RequestEditSession(client_id_, session,
                              TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
                              &hr_session);
      session->Release();
    }
  }
  DropCompositionRef();
}

bool TextService::IsSecureFocus(ITfContext* context) {
  if (focus_secure_) return true;
  if (!focus_info_known_ && context != nullptr) {
    // 按键回调里允许同步编辑会话，这里补读获得焦点时没读到的字段类型。
    std::string before;
    bool secure = false;
    if (ReadFocusInfo(context, before, secure)) {
      focus_info_known_ = true;
      SetSecureFocus(secure);
    } else {
      SetSecureFocus(IsWin32PasswordFocus());
    }
  }
  return focus_secure_;
}

}  // namespace suzu::win::tip
