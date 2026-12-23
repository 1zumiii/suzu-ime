// 内核 DLL 的入口：导出 SuzuTipCoreGetApi，由外壳 SuzuTIP.dll 加载（见 core_api.h）。
// 内核加载后常驻进程，不卸载：系统、定时器或排队的编辑会话可能还引用着旧内核的代码。
#include <algorithm>
#include <cstring>
#include <new>
#include <string>

#include "candidate_window.h"
#include "core_api.h"
#include "core_identity.h"
#include "text_service.h"
#include "tip_build_info.h"

namespace suzu::win::tip {
namespace {

HINSTANCE g_core_instance = nullptr;

HRESULT STDMETHODCALLTYPE CreateService(ITfTextInputProcessorEx** out) {
  if (out == nullptr) return E_POINTER;
  *out = nullptr;
  try {
    *out = new (std::nothrow) TextService();
    return *out != nullptr ? S_OK : E_OUTOFMEMORY;
  } catch (...) {
    return E_FAIL;
  }
}

BOOL STDMETHODCALLTYPE CanSwitch(ITfTextInputProcessorEx* service) {
  return service != nullptr && static_cast<TextService*>(service)->CanSwitch() ? TRUE : FALSE;
}

// 文件名 SuzuTipCore-<哈希>.dll 里的哈希。没按这个格式命名时返回 "dev"。
std::string CoreHash() {
  wchar_t path[MAX_PATH * 4]{};
  const DWORD n = GetModuleFileNameW(g_core_instance, path, static_cast<DWORD>(std::size(path)));
  std::wstring name(path, n < std::size(path) ? n : 0);
  name = name.substr(name.find_last_of(L"\\/") + 1);
  const size_t dash = name.find(L'-'), dot = name.rfind(L'.');
  if (dash == std::wstring::npos || dot == std::wstring::npos || dot <= dash + 1) return "dev";
  std::string hash;
  for (size_t i = dash + 1; i < dot && hash.size() < 32; ++i) {
    hash.push_back(name[i] < 0x80 ? static_cast<char>(name[i]) : '?');
  }
  return hash;
}

}  // namespace
}  // namespace suzu::win::tip

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/) {
  if (reason == DLL_PROCESS_ATTACH) {
    suzu::win::tip::g_core_instance = instance;
    suzu::win::tip::CandidateWindow::SetModuleInstance(instance);
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

STDAPI SuzuTipCoreGetApi(const suzu::win::tip::SuzuTipShellInfo* shell, suzu::win::tip::SuzuTipCoreApi* api) {
  using namespace suzu::win::tip;
  if (api == nullptr || shell == nullptr) return E_POINTER;
  if (shell->abi_version != kSuzuTipCoreAbi) return E_NOINTERFACE;
  if (api->size < sizeof(uint32_t) * 2) return E_INVALIDARG;
  try {
    SuzuTipCoreApi mine{};
    mine.size = static_cast<uint32_t>(sizeof(mine));
    mine.abi_version = kSuzuTipCoreAbi;
    mine.create = &CreateService;
    mine.can_switch = &CanSwitch;
    const size_t n = (std::min)(static_cast<size_t>(api->size), sizeof(mine));
    std::memcpy(api, &mine, n);
    api->size = static_cast<uint32_t>(n);
    // 同一进程里两个线程可能同时来取接口：名字只在第一次设置。
    static const bool named = [shell] {
      ClientName() = "SuzuTIP product=" SUZU_TIP_PRODUCT " commit=" SUZU_TIP_COMMIT " core=" + CoreHash() +
                     " shell=" + std::to_string(shell->shell_version) + " abi=" + std::to_string(kSuzuTipCoreAbi);
      return true;
    }();
    (void)named;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}
