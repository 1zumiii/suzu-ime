#include "shell_service.h"

#include <utility>

namespace suzu::win::tip {
namespace {

constexpr wchar_t kWndClass[] = L"SuzuTipShellMessage";
constexpr UINT kMsgSwitch = WM_APP + 1;
// 一直不失去焦点的软件收不到焦点通知：打字时每隔这么久顺便看一次 current.txt。
constexpr ULONGLONG kCheckIntervalMs = 5000;

// 外壳加载过内核、登记过窗口类之后不能再被卸载。
bool PinShell() noexcept {
  HMODULE self = nullptr;
  return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&PinShell), &self) != FALSE;
}

HINSTANCE ShellInstance() noexcept {
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&PinShell), &self);
  return self;
}

bool ModifierHeld() noexcept {
  for (const int vk : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
    if ((GetKeyState(vk) & 0x8000) != 0) return true;
  }
  return false;
}

}  // namespace

ShellService::ShellService() { DllAddRef(); }

ShellService::~ShellService() {
  Deactivate();
  DllRelease();
}

STDMETHODIMP ShellService::QueryInterface(REFIID riid, void** ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor) ||
      IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
    *ppv = static_cast<ITfTextInputProcessorEx*>(this);
  } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
    *ppv = static_cast<ITfKeyEventSink*>(this);
  } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
    *ppv = static_cast<ITfThreadMgrEventSink*>(this);
  } else {
    return E_NOINTERFACE;
  }
  AddRef();
  return S_OK;
}

STDMETHODIMP_(ULONG) ShellService::AddRef() { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }

STDMETHODIMP_(ULONG) ShellService::Release() {
  const ULONG left = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
  if (left == 0) delete this;
  return left;
}

// ---- 激活与停用 ----

STDMETHODIMP ShellService::Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) {
  return ActivateEx(thread_mgr, client_id, 0);
}

STDMETHODIMP ShellService::ActivateEx(ITfThreadMgr* thread_mgr, TfClientId client_id, DWORD flags) {
  if (thread_mgr == nullptr) return E_INVALIDARG;
  try {
    Deactivate();
    if (!PinShell()) return E_FAIL;
    ++epoch_;
    thread_mgr_ = thread_mgr;
    thread_mgr_->AddRef();
    client_id_ = client_id;
    flags_ = flags;
    if (!AdviseSinks()) {
      Deactivate();
      return E_FAIL;
    }
    CreateMessageWindow();  // 建不起来只是不能热切换，照常打字
    StartFirst();
    // 一个内核都用不了时仍算激活成功：按键全部交给软件，获得焦点时再试。
    return S_OK;
  } catch (...) {
    Deactivate();
    return E_FAIL;
  }
}

STDMETHODIMP ShellService::Deactivate() {
  ++epoch_;
  // 先停收按键，再停内核，与原来单个 DLL 时的顺序相同。
  UnadviseSinks();
  // 先摘下来再调用：内核停用途中可能重入到这里。
  Core core = std::exchange(core_, Core{});
  if (core) core.tip->Deactivate();
  Destroy(core);
  if (hwnd_ != nullptr) {
    const HWND h = std::exchange(hwnd_, nullptr);
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    if (GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId()) DestroyWindow(h);
    else PostMessageW(h, WM_CLOSE, 0, 0);
  }
  if (thread_mgr_ != nullptr) std::exchange(thread_mgr_, nullptr)->Release();
  client_id_ = TF_CLIENTID_NULL;
  claimed_ = pending_ = posted_ = false;
  return S_OK;
}

bool ShellService::AdviseSinks() {
  ITfKeystrokeMgr* ks = nullptr;
  if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&ks))) && ks != nullptr) {
    key_advised_ = SUCCEEDED(ks->AdviseKeyEventSink(client_id_, static_cast<ITfKeyEventSink*>(this), TRUE));
    ks->Release();
  }
  if (!key_advised_) return false;
  ITfSource* source = nullptr;
  if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) && source != nullptr) {
    // 登记不上只是少一个检查新内核的时机
    if (FAILED(source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this),
                                  &focus_cookie_))) {
      focus_cookie_ = TF_INVALID_COOKIE;
    }
    source->Release();
  }
  return true;
}

void ShellService::UnadviseSinks() {
  if (thread_mgr_ == nullptr) return;
  if (key_advised_) {
    ITfKeystrokeMgr* ks = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&ks))) && ks != nullptr) {
      ks->UnadviseKeyEventSink(client_id_);
      ks->Release();
    }
    key_advised_ = false;
  }
  if (focus_cookie_ != TF_INVALID_COOKIE) {
    ITfSource* source = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) &&
        source != nullptr) {
      source->UnadviseSink(focus_cookie_);
      source->Release();
    }
    focus_cookie_ = TF_INVALID_COOKIE;
  }
}

// ---- 内核 ----

bool ShellService::Create(const std::wstring& name, Core& out) {
  Core c;
  c.name = name;
  if (!CoreStore::Load(name, c.api)) return false;
  if (SUCCEEDED(c.api.create(&c.tip)) && c.tip != nullptr &&
      SUCCEEDED(c.tip->QueryInterface(IID_ITfKeyEventSink, reinterpret_cast<void**>(&c.keys))) && c.keys != nullptr) {
    out = c;
    return true;
  }
  Destroy(c);
  CoreStore::MarkFailed(name);
  return false;
}

void ShellService::Destroy(Core& core) noexcept {
  if (core.keys != nullptr) core.keys->Release();
  if (core.tip != nullptr) core.tip->Release();
  core.keys = nullptr;
  core.tip = nullptr;
  core.name.clear();
}

bool ShellService::Start(const std::wstring& name, Core& out) {
  Core c;
  if (thread_mgr_ == nullptr || !Create(name, c)) return false;
  const unsigned epoch = epoch_;
  const HRESULT hr = c.tip->ActivateEx(thread_mgr_, client_id_, flags_);
  if (FAILED(hr) || epoch != epoch_) {
    c.tip->Deactivate();
    Destroy(c);
    if (epoch == epoch_) CoreStore::MarkFailed(name);
    return false;
  }
  out = c;
  CoreStore::SetInUse(name);
  return true;
}

void ShellService::StartFirst() {
  seen_ = CoreStore::Stamp();
  checked_ms_ = GetTickCount64();
  const CoreConfig cfg = CoreStore::ReadConfig();
  // 不热切换时，同一进程里后激活的线程也用已经在用的内核，不新旧混用。
  const std::wstring in_use = cfg.hot_switch ? std::wstring() : CoreStore::InUse();
  if (!in_use.empty() && Start(in_use, core_)) return;
  if (Start(cfg.current, core_)) return;
  Start(cfg.previous, core_);
}

// ---- 切换 ----

void ShellService::CheckForUpdate() noexcept {
  checked_ms_ = GetTickCount64();
  const ConfigStamp now = CoreStore::Stamp();
  if (!(now == seen_)) {
    seen_ = now;
    pending_ = true;
  }
  if (!core_) pending_ = true;
  RequestSwitch();
}

void ShellService::RequestSwitch() noexcept {
  if (!pending_ || posted_ || hwnd_ == nullptr) return;
  posted_ = PostMessageW(hwnd_, kMsgSwitch, 0, 0) != FALSE;
}

void ShellService::TrySwitch() {
  if (!pending_ || switching_ || depth_ != 0 || thread_mgr_ == nullptr) return;
  if (!core_) {
    pending_ = false;
    switching_ = true;
    StartFirst();
    switching_ = false;
    return;
  }
  const CoreConfig cfg = CoreStore::ReadConfig();
  if (!cfg.hot_switch || cfg.current.empty() || cfg.current == core_.name || CoreStore::HasFailed(cfg.current)) {
    pending_ = false;
    return;
  }
  // 条件不满足就留着 pending_，松开键或再次获得焦点时重试。
  if (claimed_ || ModifierHeld() || !core_.api.can_switch(core_.tip)) return;

  pending_ = false;
  // 先把新内核加载好、对象建好，再停旧的。到这一步为止旧内核一直在工作。
  Core next;
  if (!Create(cfg.current, next)) return;
  switching_ = true;
  const unsigned epoch = epoch_;
  Core old = std::exchange(core_, Core{});
  old.tip->Deactivate();
  if (epoch == epoch_) {
    const HRESULT hr = next.tip->ActivateEx(thread_mgr_, client_id_, flags_);
    if (SUCCEEDED(hr) && epoch == epoch_) {
      core_ = std::exchange(next, Core{});
      CoreStore::SetInUse(core_.name);
    } else {
      next.tip->Deactivate();
      if (epoch == epoch_) {
        CoreStore::MarkFailed(next.name);
        const HRESULT back = old.tip->ActivateEx(thread_mgr_, client_id_, flags_);
        if (SUCCEEDED(back) && epoch == epoch_) core_ = std::exchange(old, Core{});
        else old.tip->Deactivate();  // 旧内核也起不来：按键交给软件，下次获得焦点时重新选一个
      }
    }
  }
  Destroy(next);
  Destroy(old);
  switching_ = false;
}

bool ShellService::CreateMessageWindow() {
  const HINSTANCE self = ShellInstance();
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = &ShellService::WndProc;
  wc.hInstance = self;
  wc.lpszClassName = kWndClass;
  RegisterClassExW(&wc);  // 已登记过时失败，不影响下面创建
  hwnd_ = CreateWindowExW(0, kWndClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
  if (hwnd_ == nullptr) return false;
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  return true;
}

LRESULT CALLBACK ShellService::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
  if (msg == kMsgSwitch) {
    if (auto* self = reinterpret_cast<ShellService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
      self->AddRef();
      self->posted_ = false;
      try {
        self->TrySwitch();
      } catch (...) {
        self->switching_ = false;
      }
      self->Release();
    }
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

// ---- 转发 ----

template <typename Fn>
HRESULT ShellService::Forward(BOOL* eaten, Fn&& fn) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  if (!core_ || switching_) return S_OK;
  // 回调里软件可能停用输入法，内核和本对象都要撑到回调返回。
  AddRef();
  ITfKeyEventSink* const keys = core_.keys;
  keys->AddRef();
  ++depth_;
  const HRESULT hr = fn(keys);
  --depth_;
  keys->Release();
  Release();
  return hr;
}

STDMETHODIMP ShellService::OnTestKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) {
  const HRESULT hr = Forward(eaten, [&](ITfKeyEventSink* k) { return k->OnTestKeyDown(context, wparam, lparam, eaten); });
  if (eaten != nullptr) claimed_ = *eaten != FALSE;
  return hr;
}

STDMETHODIMP ShellService::OnKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) {
  const HRESULT hr = Forward(eaten, [&](ITfKeyEventSink* k) { return k->OnKeyDown(context, wparam, lparam, eaten); });
  claimed_ = false;
  return hr;
}

STDMETHODIMP ShellService::OnTestKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) {
  const HRESULT hr = Forward(eaten, [&](ITfKeyEventSink* k) { return k->OnTestKeyUp(context, wparam, lparam, eaten); });
  claimed_ = false;
  if (GetTickCount64() - checked_ms_ >= kCheckIntervalMs) CheckForUpdate();
  else RequestSwitch();
  return hr;
}

STDMETHODIMP ShellService::OnKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) {
  const HRESULT hr = Forward(eaten, [&](ITfKeyEventSink* k) { return k->OnKeyUp(context, wparam, lparam, eaten); });
  claimed_ = false;
  RequestSwitch();
  return hr;
}

STDMETHODIMP ShellService::OnPreservedKey(ITfContext* context, REFGUID rguid, BOOL* eaten) {
  return Forward(eaten, [&](ITfKeyEventSink* k) { return k->OnPreservedKey(context, rguid, eaten); });
}

STDMETHODIMP ShellService::OnSetFocus(BOOL foreground) {
  BOOL unused = FALSE;
  const HRESULT hr = Forward(&unused, [&](ITfKeyEventSink* k) { return k->OnSetFocus(foreground); });
  if (foreground) CheckForUpdate();
  return hr;
}

STDMETHODIMP ShellService::OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr* /*previous*/) {
  if (focus != nullptr) CheckForUpdate();
  return S_OK;
}

}  // namespace suzu::win::tip
