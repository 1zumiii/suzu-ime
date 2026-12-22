#include "tray_wiring.h"

#include <windows.h>
#include <shellapi.h>

#include <chrono>
#include <future>
#include <memory>
#include <utility>

#include "control_dispatcher.h"
#include "core_bridge.h"
#include "core_queue.h"

namespace suzu::win::server {

TrayCallbacks BuildTrayCallbacks(CoreQueue& core_queue,
                                 CoreBridge& core_bridge,
                                 ControlDispatcher& dispatcher,
                                 const std::wstring& settings_exe,
                                 const std::wstring& user_dir,
                                 std::function<void()> on_session_end) {
  TrayCallbacks tc;
  tc.query_menu_state = [&core_queue, &core_bridge]() -> TrayMenuState {
    auto prom = std::make_shared<std::promise<TrayMenuState>>();
    auto fut = prom->get_future();
    const bool queued = core_queue.Enqueue([prom, &core_bridge]() mutable {
      TrayMenuState ms{};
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
      if (const auto* api = core_bridge.management_api();
          api && api->ai_get_status && core_bridge.raw_core()) {
        SuzuAiStatus ai{};
        SUZU_STRUCT_INIT(SuzuAiStatus, ai);
        if (api->ai_get_status(core_bridge.raw_core(), &ai) == SUZU_OK) {
          ms.has_ai_status = true;
          ms.ai_state = ai.state;
          ms.trip_reason = ai.trip_reason;
        }
      }
      prom->set_value(ms);
    });
    if (!queued) return TrayMenuState{};
    if (fut.wait_for(std::chrono::milliseconds(300)) ==
        std::future_status::ready) {
      return fut.get();
    }
    return TrayMenuState{};
  };
  tc.on_toggle_ascii_mode = [&core_queue, &core_bridge]() {
    core_queue.Enqueue(
        [&core_bridge]() { core_bridge.ToggleOptionAllSessions("ascii_mode"); });
  };
  tc.on_toggle_traditionalization = [&core_queue, &core_bridge]() {
    core_queue.Enqueue([&core_bridge]() {
      core_bridge.ToggleOptionAllSessions("traditionalization");
    });
  };
  tc.on_toggle_ascii_punct = [&core_queue, &core_bridge]() {
    core_queue.Enqueue([&core_bridge]() {
      core_bridge.ToggleOptionAllSessions("ascii_punct");
    });
  };
  tc.on_toggle_ai = [&core_queue, &core_bridge]() {
    core_queue.Enqueue([&core_bridge]() {
      const auto* api = core_bridge.management_api();
      if (!api || !api->ai_get_status || !api->ai_set_enabled ||
          !core_bridge.raw_core()) {
        return;
      }
      SuzuAiStatus ai{};
      SUZU_STRUCT_INIT(SuzuAiStatus, ai);
      if (api->ai_get_status(core_bridge.raw_core(), &ai) != SUZU_OK) return;
      const bool enable = (ai.state == SUZU_AI_DISABLED);
      api->ai_set_enabled(core_bridge.raw_core(), enable);
    });
  };
  tc.on_restore_ai = [&core_queue, &core_bridge]() {
    core_queue.Enqueue([&core_bridge]() {
      const auto* api = core_bridge.management_api();
      if (api && api->ai_reset_breaker && core_bridge.raw_core()) {
        api->ai_reset_breaker(core_bridge.raw_core());
      }
    });
  };
  tc.on_open_settings = [settings_exe]() {
    ShellExecuteW(nullptr, L"open", settings_exe.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
  };
  tc.on_sync = [&core_queue, &dispatcher]() {
    auto prom = std::make_shared<std::promise<void>>();
    auto fut = prom->get_future();
    if (core_queue.Enqueue([prom, &dispatcher]() mutable {
          dispatcher.TriggerSyncUserData();
          prom->set_value();
        })) {
      fut.wait();
    }
  };
  tc.on_notification_click = [settings_exe]() {
    ShellExecuteW(nullptr, L"open", settings_exe.c_str(), L"--show-update", nullptr,
                  SW_SHOWNORMAL);
  };
  tc.on_open_user_dir = [user_dir]() {
    ShellExecuteW(nullptr, L"open", user_dir.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
  };
  tc.on_session_end = std::move(on_session_end);
  return tc;
}

}  // namespace suzu::win::server
