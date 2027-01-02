#include "tray_wiring.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <chrono>
#include <thread>
#include <utility>

#include "control_dispatcher.h"
#include "core_bridge.h"
#include "core_queue.h"
#include "server_log.h"
#include "suzu_core.h"

namespace suzu::win::server {

namespace {

using protocol::ErrorCode;

bool LaunchPathAsync(std::wstring path) {
  if (path.empty()) return false;
  try {
    std::thread([target = std::move(path)]() {
      const INT_PTR rc = reinterpret_cast<INT_PTR>(ShellExecuteW(
          nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
      if (rc <= 32) {
        ServerLog("stage=menu_launch failed code=%lld", static_cast<long long>(rc));
      }
    }).detach();
    return true;
  } catch (...) {
    ServerLog("stage=menu_launch thread_create_failed");
    return false;
  }
}

MenuAiSnapshot ReadAiSnapshot(CoreBridge& bridge) {
  MenuAiSnapshot out{};
  const auto* api = bridge.management_api();
  if (api && api->ai_get_status && bridge.raw_core()) {
    SuzuAiStatus ai{};
    SUZU_STRUCT_INIT(SuzuAiStatus, ai);
    if (api->ai_get_status(bridge.raw_core(), &ai) == SUZU_OK) {
      out.has_status = true;
      out.ai_state = ai.state;
      out.trip_reason = ai.trip_reason;
    }
  }
  return out;
}

}  // namespace

InputMenuBackend MakeServerMenuBackend(CoreQueue& core_queue,
                                       CoreBridge& core_bridge,
                                       ControlDispatcher& dispatcher,
                                       const std::wstring& settings_exe,
                                       const std::wstring& user_dir) {
  InputMenuBackend b;
  b.query_session_state = [&core_queue, &core_bridge](
                              uint64_t session_id,
                              MenuSessionState& out) -> bool {
    return RunBoundedOnQueue(
        core_queue, "menu.query_session", std::chrono::milliseconds(100),
        [&core_bridge, session_id]() {
          MenuSessionState ms{};
          bool v = false;
          if (core_bridge.ReadSessionOption(session_id, "ascii_mode", v)) {
            ms.has_session = true;
            ms.ascii_mode = v;
          }
          if (core_bridge.ReadSessionOption(session_id, "traditionalization",
                                            v)) {
            ms.has_session = true;
            ms.traditionalization = v;
          }
          if (core_bridge.ReadSessionOption(session_id, "ascii_punct", v)) {
            ms.has_session = true;
            ms.ascii_punct = v;
          }
          ms.ai = ReadAiSnapshot(core_bridge);
          return ms;
        },
        out);
  };
  b.query_active_state = [&core_queue,
                          &core_bridge](MenuSessionState& out) -> bool {
    return RunBoundedOnQueue(
        core_queue, "menu.query_tray", std::chrono::milliseconds(300),
        [&core_bridge]() {
          MenuSessionState ms{};
          bool v = false;
          if (core_bridge.ReadActiveOption("ascii_mode", v)) {
            ms.has_session = true;
            ms.ascii_mode = v;
          }
          if (core_bridge.ReadActiveOption("traditionalization", v)) {
            ms.has_session = true;
            ms.traditionalization = v;
          }
          if (core_bridge.ReadActiveOption("ascii_punct", v)) {
            ms.has_session = true;
            ms.ascii_punct = v;
          }
          ms.ai = ReadAiSnapshot(core_bridge);
          return ms;
        },
        out);
  };
  b.set_session_option = [&core_queue, &core_bridge](
                             uint64_t session_id, const char* option,
                             bool value) -> MenuOptionResult {
    MenuOptionResult res{};
    if (!RunBoundedOnQueue(
            core_queue, "menu.set_option", std::chrono::milliseconds(120),
            [&core_bridge, session_id, option, value]() {
              MenuOptionResult r{};
              r.error = core_bridge.SetSessionOption(
                  session_id, option, value, r.ascii_mode, r.composing);
              return r;
            },
            res)) {
      res.error = ErrorCode::kServerNotReady;
    }
    return res;
  };
  b.set_all_sessions_option = [&core_queue, &core_bridge](const char* option,
                                                          bool value) -> bool {
    return core_queue.Enqueue(
        [&core_bridge, option, value]() {
          core_bridge.SetOptionAllSessions(option, value);
        },
        "tray.set_option");
  };
  b.enqueue_set_ai_enabled = [&core_queue, &core_bridge](bool enable) -> bool {
    return core_queue.Enqueue(
        [&core_bridge, enable]() {
          const auto* api = core_bridge.management_api();
          if (api && api->ai_set_enabled && core_bridge.raw_core()) {
            (void)api->ai_set_enabled(core_bridge.raw_core(), enable);
          }
        },
        "menu.set_ai");
  };
  b.restore_ai_if_tripped = [&core_queue, &core_bridge]() -> RestoreAiResult {
    RestoreAiResult res = RestoreAiResult::kUnavailable;
    if (!RunBoundedOnQueue(
            core_queue, "menu.restore_ai", std::chrono::milliseconds(120),
            [&core_bridge]() {
              const auto* api = core_bridge.management_api();
              if (!api || !api->ai_get_status || !api->ai_reset_breaker ||
                  !core_bridge.raw_core()) {
                return RestoreAiResult::kUnavailable;
              }
              SuzuAiStatus ai{};
              SUZU_STRUCT_INIT(SuzuAiStatus, ai);
              if (api->ai_get_status(core_bridge.raw_core(), &ai) != SUZU_OK) {
                return RestoreAiResult::kUnavailable;
              }
              if (ai.state != SUZU_AI_TRIPPED ||
                  ai.trip_reason == SUZU_TRIP_STALLED) {
                return RestoreAiResult::kRejected;
              }
              return api->ai_reset_breaker(core_bridge.raw_core()) == SUZU_OK
                         ? RestoreAiResult::kRestored
                         : RestoreAiResult::kRejected;
            },
            res)) {
      return RestoreAiResult::kUnavailable;
    }
    return res;
  };
  b.enqueue_sync_user_data = [&core_queue, &dispatcher]() -> bool {
    return core_queue.Enqueue(
        [&dispatcher]() { dispatcher.TriggerSyncUserData(); }, "menu.sync");
  };
  b.launch_settings = [settings_exe]() -> bool {
    return LaunchPathAsync(settings_exe);
  };
  b.launch_user_dir = [user_dir]() -> bool {
    return LaunchPathAsync(user_dir);
  };
  b.clock_ms = []() noexcept { return GetTickCount64(); };
  return b;
}

TrayCallbacks BuildTrayCallbacks(InputMenuService& menu_service,
                                 const std::wstring& settings_exe,
                                 std::function<void()> on_session_end) {
  TrayCallbacks tc;
  tc.query_menu_state = [&menu_service]() {
    return menu_service.QueryTrayMenuState();
  };
  tc.on_menu_command = [&menu_service](protocol::InputMenuCommand cmd) {
    menu_service.ExecuteTrayCommand(cmd);
  };
  tc.on_open_settings = [settings_exe]() {
    ShellExecuteW(nullptr, L"open", settings_exe.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
  };
  tc.on_notification_click = [settings_exe]() {
    ShellExecuteW(nullptr, L"open", settings_exe.c_str(), L"--show-update",
                  nullptr, SW_SHOWNORMAL);
  };
  tc.on_session_end = std::move(on_session_end);
  return tc;
}

}  // namespace suzu::win::server
