#include "text_service.h"

namespace suzu::win::tip {

HostCapabilities ProbeHostCapabilities(uint32_t tsf_activate_flags) noexcept {
  HostCapabilities caps;
#ifdef TF_TMF_IMMERSIVEMODE
  if ((tsf_activate_flags & TF_TMF_IMMERSIVEMODE) != 0) {
    caps.kind = HostKind::kImmersiveRestricted;
    caps.can_connect_desktop_pipe = false;
    caps.can_show_floating_window = false;
    return caps;
  }
#else
  (void)tsf_activate_flags;
#endif
  caps.kind = HostKind::kDesktop;
  caps.can_connect_desktop_pipe = true;
  caps.can_show_floating_window = true;
  return caps;
}

TextService::TextService() { DllAddRef(); }

TextService::~TextService() {
  Deactivate();
  DllRelease();
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
  if (ppv == nullptr) {
    return E_POINTER;
  }
  *ppv = nullptr;
  try {
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
      *ppv = static_cast<ITfTextInputProcessorEx*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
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
  if (thread_mgr == nullptr) {
    return E_INVALIDARG;
  }
  try {
    Deactivate();
    thread_mgr_ = thread_mgr;
    thread_mgr_->AddRef();
    client_id_ = client_id;
    host_caps_ = ProbeHostCapabilities(static_cast<uint32_t>(flags));
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::Deactivate() {
  try {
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

}  // namespace suzu::win::tip
