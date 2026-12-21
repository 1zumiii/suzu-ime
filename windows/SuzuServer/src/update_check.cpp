#include "update_check.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

namespace suzu::win::server {
namespace {

constexpr DWORD kFirstDelayMs = 60 * 1000;
// 每小时唤醒一次，由 UpdateService.ShouldAutoCheck 按 6 小时判断到期，避免卡边界晚一倍。
constexpr DWORD kIntervalMs = 1 * 3600 * 1000;
constexpr DWORD kRunTimeoutMs = 120 * 1000;
constexpr DWORD kExitNotify = 10;  // 与 UpdateService.ExitNotify 一致

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

}  // namespace

std::wstring ReadNotifiedVersion(const std::string& json) {
  const std::string key = "\"lastNotifiedVersion\"";
  size_t i = json.find(key);
  if (i == std::string::npos) return {};
  i = json.find(':', i + key.size());
  if (i == std::string::npos) return {};
  i = json.find('"', i + 1);
  if (i == std::string::npos) return {};
  const size_t end = json.find('"', i + 1);
  if (end == std::string::npos || end - i - 1 > 32) return {};
  const std::string v = json.substr(i + 1, end - i - 1);
  for (char c : v) {
    if (!(c == '.' || (c >= '0' && c <= '9'))) return {};
  }
  return Utf8ToWide(v);
}

UpdateCheckTimer::~UpdateCheckTimer() { Stop(); }

void UpdateCheckTimer::Start(std::wstring settings_exe, std::wstring state_file,
                             std::function<void(const std::wstring&)> on_notify) {
  if (thread_.joinable()) return;
  settings_exe_ = std::move(settings_exe);
  state_file_ = std::move(state_file);
  on_notify_ = std::move(on_notify);
  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!stop_event_) return;
  thread_ = std::thread(&UpdateCheckTimer::ThreadProc, this);
}

void UpdateCheckTimer::Stop() {
  if (stop_event_) SetEvent(static_cast<HANDLE>(stop_event_));
  if (thread_.joinable()) thread_.join();
  if (stop_event_) {
    CloseHandle(static_cast<HANDLE>(stop_event_));
    stop_event_ = nullptr;
  }
}

void UpdateCheckTimer::ThreadProc() {
  DWORD wait = kFirstDelayMs;
  while (WaitForSingleObject(static_cast<HANDLE>(stop_event_), wait) == WAIT_TIMEOUT) {
    RunOnce();
    wait = kIntervalMs;
  }
}

void UpdateCheckTimer::RunOnce() {
  if (GetFileAttributesW(settings_exe_.c_str()) == INVALID_FILE_ATTRIBUTES) return;
  std::wstring cmd = L"\"" + settings_exe_ + L"\" --background-update-check";
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) {
    return;
  }
  CloseHandle(pi.hThread);
  HANDLE waits[2] = {pi.hProcess, static_cast<HANDLE>(stop_event_)};
  const DWORD r = WaitForMultipleObjects(2, waits, FALSE, kRunTimeoutMs);
  DWORD code = 0;
  if (r == WAIT_OBJECT_0) {
    GetExitCodeProcess(pi.hProcess, &code);
  } else {
    TerminateProcess(pi.hProcess, 1);
  }
  CloseHandle(pi.hProcess);
  std::fprintf(stderr, "[suzu_server] stage=update_check exit=%lu\n", code);
  std::fflush(stderr);
  if (code != kExitNotify || !on_notify_) return;
  std::ifstream in(state_file_, std::ios::binary);
  const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::wstring version = ReadNotifiedVersion(json);
  if (!version.empty()) on_notify_(version);
}

}  // namespace suzu::win::server
