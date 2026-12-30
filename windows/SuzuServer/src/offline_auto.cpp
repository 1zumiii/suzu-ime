#include "offline_auto.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <realtimeapiset.h>
#include <wtsapi32.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "server_log.h"
#include "util/json_lite.h"

namespace suzu::win::server {

namespace json = suzu::input::json;

OfflineAuto OfflineAuto::Parse(const std::string& text) {
  OfflineAuto s;
  std::vector<std::pair<std::string, json::Value>> kv;
  std::string err;
  if (!json::parse_flat_object(text, &kv, &err)) return s;
  for (const auto& [key, v] : kv) {
    const bool number = v.kind == json::Value::Number, flag = v.kind == json::Value::Bool, str = v.kind == json::Value::String;
    if (key == "on" && flag) s.on = v.b;
    else if (key == "last" && number) s.last = v.num;
    else if (key == "failure" && str) s.failure = v.str;
    else if (key == "not_before" && number) s.not_before = v.num;
    else if (key == "needs_user" && flag) s.needs_user = v.b;
    else if (key == "day" && str) s.day = v.str;
    else if (key == "uploads" && number) s.uploads = static_cast<int>(v.num);
  }
  return s;
}

std::string OfflineAuto::DayOf(double now) {
  const std::time_t t = static_cast<std::time_t>(now);
  std::tm tm{};
  if (localtime_s(&tm, &t) != 0) return {};
  return std::to_string(tm.tm_year + 1900) + "-" + std::to_string(tm.tm_mon + 1) + "-" + std::to_string(tm.tm_mday);
}

bool OfflineAuto::Due(const Moment& m) const {
  if (!on || needs_user) return false;
  if (not_before && m.now < *not_before && !(m.recovered && failure == "network")) return false;
  const double since = last ? m.now - *last : std::numeric_limits<double>::infinity();
  if (since < 0) return true;   // 系统时间往回调过
  const double gap = uploads >= kBusyDay && day == DayOf(m.now) ? kHour : kGap;
  if (m.away) return m.dirty && since >= gap;
  if (m.composing) return false;
  if (m.back && m.now - *m.back >= kSettle && since >= gap) return true;
  return since >= kHour + m.jitter;
}

namespace {

constexpr DWORD kTickMs = 5000;
constexpr double kRunLimit = 900;   // 设置程序自己最多做 5 分钟，到这时还在就是卡住了

double Now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

bool SessionAway() {
  LPWSTR raw = nullptr;
  DWORD size = 0;
  if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &raw, &size)) return false;
  bool away = false;
  if (size >= sizeof(WTSINFOEXW)) {
    const auto* info = reinterpret_cast<const WTSINFOEXW*>(raw);
    if (info->Level == 1) {
      const auto& s = info->Data.WTSInfoExLevel1;
      away = s.SessionFlags == WTS_SESSIONSTATE_LOCK || s.SessionState != WTSActive;   // 锁屏，或切到了别的用户
    }
  }
  WTSFreeMemory(raw);
  return away;
}

double IdleSeconds() {
  LASTINPUTINFO info{sizeof(info), 0};
  return GetLastInputInfo(&info) ? (GetTickCount() - info.dwTime) / 1000.0 : 0;
}

// 只有内网也算有网，WebDAV 可能就在内网里
bool Online() {
  static const auto hint = reinterpret_cast<decltype(&GetNetworkConnectivityHint)>(
      reinterpret_cast<void*>(GetProcAddress(LoadLibraryExW(L"iphlpapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "GetNetworkConnectivityHint")));
  NL_NETWORK_CONNECTIVITY_HINT h{};
  return !hint || hint(&h) != NO_ERROR || h.ConnectivityLevel != NetworkConnectivityLevelHintNone;
}

// 睡眠了多久（毫秒，从开机算起）
long long SleptMs() {
  ULONGLONG awake = 0;
  QueryUnbiasedInterruptTime(&awake);
  return static_cast<long long>(GetTickCount64()) - static_cast<long long>(awake / 10000);
}

std::string ReadAll(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

HANDLE Launch(const std::wstring& exe, const std::wstring& user_dir) {
  std::wstring cmd = L"\"" + exe + L"\" --sync-offline \"" + user_dir + L"\"";
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                      nullptr, &si, &pi)) {
    return nullptr;
  }
  CloseHandle(pi.hThread);
  return pi.hProcess;
}

}  // namespace

OfflineAutoSync::~OfflineAutoSync() { Stop(); }

void OfflineAutoSync::Start(std::wstring settings_exe, std::wstring user_dir, Input input) {
  if (thread_.joinable()) return;
  settings_exe_ = std::move(settings_exe);
  user_dir_ = std::move(user_dir);
  input_ = std::move(input);
  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (stop_event_) thread_ = std::thread(&OfflineAutoSync::Loop, this);
}

void OfflineAutoSync::Stop() {
  if (stop_event_) SetEvent(static_cast<HANDLE>(stop_event_));
  if (thread_.joinable()) thread_.join();
  if (stop_event_) CloseHandle(static_cast<HANDLE>(stop_event_));
  stop_event_ = nullptr;
}

void OfflineAutoSync::Loop() {
  const auto dir = std::filesystem::path(user_dir_) / L"suzu_sync";
  std::mt19937 random(std::random_device{}());
  std::uniform_real_distribution<double> spread(0, 600);
  double jitter = spread(random), pause = 0, began = 0;
  std::optional<double> back = Now();
  bool was_away = false, was_online = true, recovered = false;
  long long slept = SleptMs();
  HANDLE running = nullptr;
  uint64_t started = 0;
  std::optional<uint64_t> synced;   // 同步到了第几次。刚启动时不知道，当作有新内容

  for (;;) {
    HANDLE waits[2] = {static_cast<HANDLE>(stop_event_), running};
    const DWORD w = WaitForMultipleObjects(running ? 2 : 1, waits, FALSE, kTickMs);
    if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) break;
    const double now = Now();
    if (running) {
      DWORD code = 1;
      if (w == WAIT_OBJECT_0 + 1) GetExitCodeProcess(running, &code);
      else if (now - began < kRunLimit) continue;
      else TerminateProcess(running, 1);
      CloseHandle(running);
      running = nullptr;
      recovered = false;
      jitter = spread(random);
      ServerLog("stage=offline_auto exit=%lu", code);
      if (code == 0) synced = started;
      else pause = now + 300;
      if (code == 3 && input_.on_stopped) input_.on_stopped();
      continue;
    }

    std::error_code ec;
    if (!std::filesystem::exists(dir / L"offline_remote.json", ec)) continue;   // 没有开启

    const long long s = SleptMs();
    if (s - slept > 2000) back = now;   // 睡眠过
    slept = s;
    const bool online = Online();
    if (online && !was_online) {
      recovered = true;
      back = now;
    }
    was_online = online;
    const bool away = SessionAway() || IdleSeconds() >= OfflineAuto::kGap;
    if (was_away && !away) back = now;
    was_away = away;

    if (!away && back && now - *back < OfflineAuto::kSettle) continue;   // 刚启动或刚回来，等网络接通
    OfflineAuto::Moment m;
    m.now = now;
    m.away = away;
    const uint64_t edits = input_.edits ? input_.edits() : 0;
    m.dirty = !synced || *synced != edits;
    m.composing = input_.composing && input_.composing();
    m.back = back;
    m.recovered = recovered;
    m.jitter = jitter;
    if (back && !m.composing && now - *back >= OfflineAuto::kSettle) back.reset();
    if (!online || now < pause || !OfflineAuto::Parse(ReadAll(dir / L"offline_auto.json")).Due(m)) continue;
    started = edits;
    began = now;
    running = Launch(settings_exe_, user_dir_);
    if (!running) {
      pause = now + OfflineAuto::kHour;
      ServerLog("stage=offline_auto start_failed=%lu", GetLastError());
    }
  }
  if (running) CloseHandle(running);
}

}  // namespace suzu::win::server
