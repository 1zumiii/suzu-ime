#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <atomic>
#include <cstring>
#include <new>

#include <suzu/win/transport/pipe_client.h>

#include "candidate_window.h"
#include "guids.h"
#include "text_service.h"

namespace suzu::win::tip {

namespace {

std::atomic<long> g_dll_ref_count{0};
HINSTANCE g_dll_instance = nullptr;

// Explicit TSF category & CLSID constants so SuzuTIP.dll needs no extra import
// libs (keeping its dependency boundary strictly to system DLLs).
constexpr wchar_t kClsidStr[] = L"{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}";
constexpr wchar_t kClsidRegPath[] =
    L"Software\\Classes\\CLSID\\{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}";
constexpr wchar_t kInprocRegPath[] =
    L"Software\\Classes\\CLSID\\{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}\\InprocServer32";
constexpr wchar_t kProfileDesc[] = L"Suzu 输入法";

constexpr GUID kCatKeyboard = {
    0x34745c63, 0xb2f0, 0x4784, {0x8b, 0x67, 0x5e, 0x12, 0xc8, 0x70, 0x1a, 0x31}};
constexpr GUID kCatDisplayAttr = {
    0x046b8c80, 0x1647, 0x40f7, {0x9b, 0x21, 0xb9, 0x3b, 0x81, 0xa4, 0xe4, 0x29}};
constexpr GUID kCatSecureMode = {
    0x49d2f9ce, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
constexpr GUID kCatUiElementEnabled = {
    0x49d2f9cf, 0x1f5e, 0x11d7, {0xa6, 0xd3, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
constexpr GUID kCatInputModeCompartment = {
    0xccf05dd7, 0x4a87, 0x11d7, {0xa6, 0xe2, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
constexpr GUID kCatComless = {
    0x364215d9, 0x75bc, 0x11d7, {0xa6, 0xef, 0x00, 0x06, 0x5b, 0x84, 0x43, 0x5c}};
constexpr GUID kCatImmersiveSupport = {
    0x13a016df, 0x560b, 0x46cd, {0x94, 0x7a, 0x4c, 0x3a, 0xf1, 0xe0, 0xe3, 0x5d}};
constexpr GUID kCatSystraySupport = {
    0x25504fb4, 0x7bab, 0x4bc1, {0x9c, 0x69, 0xcf, 0x81, 0x89, 0x0f, 0x0e, 0xf5}};

constexpr GUID kCategories[] = {
    kCatKeyboard,
    kCatDisplayAttr,
    kCatSecureMode,
    kCatUiElementEnabled,
    kCatInputModeCompartment,
    kCatComless,
    kCatImmersiveSupport,
    kCatSystraySupport,
};

HRESULT RegisterComServer(const wchar_t* dll_path) {
  HKEY key = nullptr;
  LONG rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kClsidRegPath, 0, nullptr,
                            REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &key,
                            nullptr);
  if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
  const wchar_t desc[] = L"Suzu Text Service";
  rc = RegSetValueExW(key, nullptr, 0, REG_SZ,
                      reinterpret_cast<const BYTE*>(desc),
                      static_cast<DWORD>(sizeof(desc)));
  RegCloseKey(key);
  if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);

  rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kInprocRegPath, 0, nullptr,
                       REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &key,
                       nullptr);
  if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
  const DWORD path_bytes =
      static_cast<DWORD>((wcslen(dll_path) + 1) * sizeof(wchar_t));
  rc = RegSetValueExW(key, nullptr, 0, REG_SZ,
                      reinterpret_cast<const BYTE*>(dll_path), path_bytes);
  if (rc == ERROR_SUCCESS) {
    const wchar_t model[] = L"Apartment";
    rc = RegSetValueExW(key, L"ThreadingModel", 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(model),
                        static_cast<DWORD>(sizeof(model)));
  }
  RegCloseKey(key);
  return rc == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(rc);
}

void UnregisterComServer() {
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, kClsidRegPath);
}

HRESULT RegisterTsfProfileAndCategories(const wchar_t* dll_path) {
  ITfInputProcessorProfileMgr* profile_mgr = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfileMgr,
                                reinterpret_cast<void**>(&profile_mgr));
  if (FAILED(hr) || profile_mgr == nullptr) return hr;

  // bEnabledByDefault = TRUE：本机新建的用户默认带上 Suzu。当前用户的输入法
  // 列表由安装器调用 SuzuServer.exe --enable-ime 添加。两者都不改默认输入法。
  hr = profile_mgr->RegisterProfile(
      kClsidSuzuTextService,
      0x0804,  // zh-CN
      kGuidSuzuProfile,
      kProfileDesc,
      static_cast<ULONG>(wcslen(kProfileDesc)),
      dll_path,
      static_cast<ULONG>(wcslen(dll_path)),
      0,
      nullptr,
      0,
      TRUE,  // bEnabledByDefault
      0);
  profile_mgr->Release();
  if (FAILED(hr)) return hr;

  ITfCategoryMgr* cat_mgr = nullptr;
  hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                        IID_ITfCategoryMgr, reinterpret_cast<void**>(&cat_mgr));
  if (FAILED(hr) || cat_mgr == nullptr) return hr;

  for (const GUID& cat : kCategories) {
    const HRESULT chr = cat_mgr->RegisterCategory(kClsidSuzuTextService, cat,
                                                  kClsidSuzuTextService);
    if (FAILED(chr)) {
      cat_mgr->Release();
      return chr;
    }
  }
  cat_mgr->Release();
  return S_OK;
}

void UnregisterTsfProfileAndCategories() {
  ITfCategoryMgr* cat_mgr = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
                                 CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                                 reinterpret_cast<void**>(&cat_mgr))) &&
      cat_mgr != nullptr) {
    for (const GUID& cat : kCategories) {
      cat_mgr->UnregisterCategory(kClsidSuzuTextService, cat,
                                  kClsidSuzuTextService);
    }
    cat_mgr->Release();
  }

  ITfInputProcessorProfileMgr* profile_mgr = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                 CLSCTX_INPROC_SERVER,
                                 IID_ITfInputProcessorProfileMgr,
                                 reinterpret_cast<void**>(&profile_mgr))) &&
      profile_mgr != nullptr) {
    profile_mgr->UnregisterProfile(kClsidSuzuTextService, 0x0804,
                                   kGuidSuzuProfile, 0);
    profile_mgr->Release();
  }

  // 上面两步只删最里层的子项，HKLM\...\CTF\TIP\{CLSID} 下会留一串空键。
  // ITfInputProcessorProfiles::Unregister 删掉整个 TIP 注册项。
  ITfInputProcessorProfiles* profiles = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                 CLSCTX_INPROC_SERVER,
                                 IID_ITfInputProcessorProfiles,
                                 reinterpret_cast<void**>(&profiles))) &&
      profiles != nullptr) {
    profiles->Unregister(kClsidSuzuTextService);
    profiles->Release();
  }
}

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
    suzu::win::tip::g_dll_instance = instance;
    suzu::win::tip::CandidateWindow::SetModuleInstance(instance);
    DisableThreadLibraryCalls(instance);
  }
  // DLL_PROCESS_DETACH 时持有加载器锁，不能加锁或调 user32；窗口类在
  // DllCanUnloadNow 里注销（COM 卸载 DLL 前调用，不在加载器锁下）。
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
  if (suzu::win::tip::DllRefCount() != 0) return S_FALSE;
  // 没有任何对象了，候选窗也都已销毁。卸载后窗口过程地址失效，先注销窗口类；
  // 若随后没有卸载，下次显示候选窗时会重新注册。
  suzu::win::tip::CandidateWindow::UnregisterWindowClass();
  return S_OK;
}

STDAPI DllRegisterServer(void) {
  (void)suzu::win::tip::kClsidStr;
  wchar_t dll_path[MAX_PATH * 4]{};
  const DWORD n = GetModuleFileNameW(suzu::win::tip::g_dll_instance, dll_path,
                                     static_cast<DWORD>(std::size(dll_path)));
  if (n == 0 || n >= std::size(dll_path)) {
    return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
  }

  HRESULT hr = suzu::win::tip::RegisterComServer(dll_path);
  if (FAILED(hr)) return hr;

  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  hr = suzu::win::tip::RegisterTsfProfileAndCategories(dll_path);
  if (SUCCEEDED(co_hr)) {
    CoUninitialize();
  }
  if (FAILED(hr)) {
    suzu::win::tip::UnregisterComServer();
  }
  return hr;
}

STDAPI DllUnregisterServer(void) {
  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  suzu::win::tip::UnregisterTsfProfileAndCategories();
  if (SUCCEEDED(co_hr)) {
    CoUninitialize();
  }
  suzu::win::tip::UnregisterComServer();
  return S_OK;
}
