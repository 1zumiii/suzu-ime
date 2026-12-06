#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <new>

#include <suzu/win/transport/pipe_client.h>

#include "guids.h"
#include "text_service.h"

namespace suzu::win::tip {

namespace {

std::atomic<long> g_dll_ref_count{0};

class ClassFactory final : public IClassFactory {
 public:
  ClassFactory() { DllAddRef(); }
  ~ClassFactory() { DllRelease(); }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    try {
      if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
        *ppv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
      }
      return E_NOINTERFACE;
    } catch (...) {
      return E_FAIL;
    }
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining =
        ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (outer != nullptr) return CLASS_E_NOAGGREGATION;
    try {
      auto* service = new (std::nothrow) TextService();
      if (service == nullptr) return E_OUTOFMEMORY;
      const HRESULT hr = service->QueryInterface(riid, ppv);
      service->Release();
      return hr;
    } catch (...) {
      return E_FAIL;
    }
  }

  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) {
      DllAddRef();
    } else {
      DllRelease();
    }
    return S_OK;
  }

 private:
  std::atomic<ULONG> ref_count_{1};
};

}  // namespace

void DllAddRef() noexcept {
  g_dll_ref_count.fetch_add(1, std::memory_order_relaxed);
}

void DllRelease() noexcept {
  g_dll_ref_count.fetch_sub(1, std::memory_order_acq_rel);
}

long DllRefCount() noexcept {
  return g_dll_ref_count.load(std::memory_order_acquire);
}

}  // namespace suzu::win::tip

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  try {
    if (!IsEqualCLSID(rclsid, suzu::win::tip::kClsidSuzuTextService)) {
      return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto* factory = new (std::nothrow) suzu::win::tip::ClassFactory();
    if (factory == nullptr) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
  } catch (...) {
    return E_FAIL;
  }
}

STDAPI DllCanUnloadNow(void) {
  return suzu::win::tip::DllRefCount() == 0 ? S_OK : S_FALSE;
}

// Skeleton stage intentionally does not touch registry or TSF profiles.
STDAPI DllRegisterServer(void) { return E_NOTIMPL; }

STDAPI DllUnregisterServer(void) { return E_NOTIMPL; }
