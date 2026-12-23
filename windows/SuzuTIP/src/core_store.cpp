#include "core_store.h"

#include <iterator>
#include <map>
#include <mutex>
#include <set>

#include "shell_version.h"

namespace suzu::win::tip {
namespace {

std::mutex g_mutex;
std::map<std::wstring, SuzuTipCoreApi>& Loaded() {
  static std::map<std::wstring, SuzuTipCoreApi> m;
  return m;
}
std::set<std::wstring>& Failed() {
  static std::set<std::wstring> s;
  return s;
}
std::wstring& InUseName() {
  static std::wstring s;
  return s;
}

// 外壳所在目录，带结尾反斜杠。
const std::wstring& ShellDir() {
  static const std::wstring dir = [] {
    HMODULE self = nullptr;
    wchar_t path[MAX_PATH * 4]{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&IsCoreFileName), &self)) {
      return std::wstring();
    }
    const DWORD n = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
    if (n == 0 || n >= std::size(path)) return std::wstring();
    const std::wstring full(path, n);
    return full.substr(0, full.find_last_of(L"\\/") + 1);
  }();
  return dir;
}

}  // namespace

bool IsCoreFileName(std::wstring_view name) noexcept {
  constexpr std::wstring_view kPrefix = L"SuzuTipCore-", kSuffix = L".dll";
  constexpr size_t kHash = 12;
  if (name.size() != kPrefix.size() + kHash + kSuffix.size() || name.substr(0, kPrefix.size()) != kPrefix ||
      name.substr(kPrefix.size() + kHash) != kSuffix) {
    return false;
  }
  for (const wchar_t c : name.substr(kPrefix.size(), kHash)) {
    if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
  }
  return true;
}

CoreConfig ParseCoreConfig(std::string_view text) {
  CoreConfig out;
  while (!text.empty()) {
    const size_t eol = text.find('\n');
    std::string_view line = text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view() : text.substr(eol + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
    const std::wstring wide(value.begin(), value.end());
    if (key == "current" && IsCoreFileName(wide)) out.current = wide;
    if (key == "previous" && IsCoreFileName(wide)) out.previous = wide;
    if (key == "hot_switch") out.hot_switch = value == "1";
  }
  return out;
}

ConfigStamp CoreStore::Stamp() noexcept {
  ConfigStamp s;
  try {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (GetFileAttributesExW((ShellDir() + L"current.txt").c_str(), GetFileExInfoStandard, &d)) {
      s.time = d.ftLastWriteTime;
      s.size = d.nFileSizeLow;
    }
  } catch (...) {
  }
  return s;
}

CoreConfig CoreStore::ReadConfig() {
  // 允许删除和改名：安装程序用改名的方式换上新的 current.txt，不能被这里挡住。
  const HANDLE h = CreateFileW((ShellDir() + L"current.txt").c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                               nullptr);
  if (h == INVALID_HANDLE_VALUE) return {};
  char buf[1024];
  DWORD got = 0;
  const BOOL ok = ReadFile(h, buf, sizeof(buf), &got, nullptr);
  CloseHandle(h);
  return ok ? ParseCoreConfig(std::string_view(buf, got)) : CoreConfig{};
}

bool CoreStore::Load(const std::wstring& name, SuzuTipCoreApi& out) {
  if (!IsCoreFileName(name) || ShellDir().empty()) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (Failed().count(name) != 0) return false;
  if (const auto it = Loaded().find(name); it != Loaded().end()) {
    out = it->second;
    return true;
  }
  const std::wstring path = ShellDir() + name;
  const HMODULE mod =
      LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  SuzuTipCoreApi api{};
  api.size = static_cast<uint32_t>(sizeof(api));
  bool ok = false;
  if (mod != nullptr) {
    const auto get = reinterpret_cast<SuzuTipCoreGetApiFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, kSuzuTipCoreGetApiName)));
    const SuzuTipShellInfo shell{static_cast<uint32_t>(sizeof(SuzuTipShellInfo)), kSuzuTipCoreAbi,
                                 SUZU_TIP_SHELL_VERSION};
    ok = get != nullptr && SUCCEEDED(get(&shell, &api)) && api.abi_version == kSuzuTipCoreAbi &&
         api.size >= sizeof(SuzuTipCoreApi) && api.create != nullptr && api.can_switch != nullptr;
    // 不用的内核也不卸载：它的入口已经执行过，卸载没有好处。
  }
  if (!ok) {
    Failed().insert(name);
    return false;
  }
  Loaded().emplace(name, api);
  out = api;
  return true;
}

void CoreStore::MarkFailed(const std::wstring& name) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Failed().insert(name);
}

bool CoreStore::HasFailed(const std::wstring& name) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return Failed().count(name) != 0;
}

std::wstring CoreStore::InUse() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return InUseName();
}

void CoreStore::SetInUse(const std::wstring& name) {
  std::lock_guard<std::mutex> lock(g_mutex);
  InUseName() = name;
}

}  // namespace suzu::win::tip
