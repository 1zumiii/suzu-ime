#include "server_lifecycle.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <sddl.h>

#include <cstdlib>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::server {

namespace {

constexpr wchar_t kInstallReadyEvent[] = L"Local\\SuzuInstallReady";
constexpr ULONGLONG kInstallHoldTicks = 3ULL * 60 * 10'000'000;   // 3 分钟，FILETIME 单位 100 ns

std::wstring InstallHoldPath() {
  wchar_t buf[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  return std::wstring(buf, n) + L"\\Suzu\\install.hold";
}

ULONGLONG NowTicks() {
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

}  // namespace

void* CreateInstallReadyEvent() {
  // 提权进程建的对象默认不给普通权限的服务打开：只放行本机登录用户等待和点亮它。
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x100002;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) {
    return nullptr;
  }
  HANDLE h = CreateEventW(&sa, TRUE, FALSE, kInstallReadyEvent);
  LocalFree(sa.lpSecurityDescriptor);
  return h;
}

void SignalInstallReady() {
  HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, kInstallReadyEvent);
  if (h == nullptr) return;
  SetEvent(h);
  CloseHandle(h);
}

void SetInstallHold() {
  const std::wstring path = InstallHoldPath();
  if (path.empty()) return;
  CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
  const std::string text = std::to_string(NowTicks() + kInstallHoldTicks);
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  CloseHandle(h);
}

void ClearInstallHold() {
  const std::wstring path = InstallHoldPath();
  if (!path.empty()) DeleteFileW(path.c_str());
}

bool InstallHoldActive() {
  const std::wstring path = InstallHoldPath();
  if (path.empty()) return false;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  char buf[32]{};
  DWORD got = 0;
  ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(h);
  const ULONGLONG until = std::strtoull(buf, nullptr, 10);
  const ULONGLONG now = NowTicks();
  if (now < until && until - now <= kInstallHoldTicks) return true;
  DeleteFileW(path.c_str());   // 过期或内容不对
  return false;
}

int RequestServerShutdown() {
  const std::wstring mutex_name = suzu::win::transport::BuildDefaultServerMutexName();
  if (mutex_name.empty()) return 0;
  HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, (mutex_name + L".Stop").c_str());
  if (ev == nullptr) return 0;
  SetEvent(ev);
  CloseHandle(ev);
  for (int i = 0; i < 80; ++i) {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, mutex_name.c_str());
    if (m == nullptr) return 0;
    CloseHandle(m);
    Sleep(100);
  }
  return 1;
}

}  // namespace suzu::win::server
