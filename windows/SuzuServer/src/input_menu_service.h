#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include <suzu/win/menu/menu_state.h>
#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/messages.h>

namespace suzu::win::server {

class ControlDispatcher;
class CoreBridge;
class CoreQueue;

struct MenuAiSnapshot {
  bool has_status = false;
  int ai_state = 0;     // SuzuAiState
  int trip_reason = 0;  // SuzuTripReason
};

struct MenuSessionState {
  bool has_session = false;
  bool ascii_mode = false;
  bool traditionalization = false;
  bool ascii_punct = false;
  MenuAiSnapshot ai;
};

struct MenuOptionResult {
  protocol::ErrorCode error = protocol::ErrorCode::kOk;
  bool ascii_mode = false;
  bool composing = false;
};

enum class RestoreAiResult {
  kRestored,
  kRejected,
  kUnavailable,
};

struct InputMenuBackend {
  std::function<bool(uint64_t session_id, MenuSessionState& out)>
      query_session_state;
  std::function<bool(MenuSessionState& out)> query_active_state;
  std::function<MenuOptionResult(uint64_t session_id,
                                 const char* option,
                                 bool value)>
      set_session_option;
  std::function<bool(const char* option, bool value)> set_all_sessions_option;
  std::function<bool(bool enable)> enqueue_set_ai_enabled;
  std::function<RestoreAiResult()> restore_ai_if_tripped;
  std::function<bool()> enqueue_sync_user_data;
  std::function<bool()> launch_settings;
  std::function<bool()> launch_user_dir;
  std::function<uint64_t()> clock_ms;
};

struct InputMenuConfig {
  bool is_writer = false;
  bool allow_external_launch = false;
  const std::atomic<bool>* desktop_menu_ready = nullptr;
};

// Shared business logic for both TrayIcon and the TIP IPC menu channels.
class InputMenuService {
 public:
  static constexpr uint64_t kAiCooldownMs = 500;
  static constexpr uint64_t kLaunchCooldownMs = 1500;
  static constexpr uint64_t kSyncCooldownMs = 2000;

  InputMenuService(InputMenuBackend backend, InputMenuConfig config);

  static protocol::InputMenuAiState MapAiState(const MenuAiSnapshot& ai) noexcept;

  protocol::ErrorCode QueryInputMenuState(
      uint64_t session_id,
      protocol::InputMenuStateResponse& out) const;

  menu::InputMenuViewState QueryTrayMenuState() const;

  protocol::ErrorCode ExecuteInputCommand(
      uint64_t session_id,
      protocol::InputMenuCommand cmd,
      protocol::ExecuteInputMenuCommandResponse& out);

  protocol::ErrorCode ExecuteDesktopCommand(
      protocol::InputMenuCommand cmd,
      protocol::ExecuteInputMenuCommandResponse& out);

  void ExecuteTrayCommand(protocol::InputMenuCommand cmd);

 private:
  bool TryAcquireCooldown(std::atomic<uint64_t>& last_ms,
                          uint64_t cooldown_ms) noexcept;
  uint64_t NowMs() const noexcept;
  bool IsDesktopMenuReady() const noexcept;

  InputMenuBackend backend_;
  InputMenuConfig config_;
  std::atomic<uint64_t> last_ai_ms_{0};
  std::atomic<uint64_t> last_settings_ms_{0};
  std::atomic<uint64_t> last_user_dir_ms_{0};
  std::atomic<uint64_t> last_sync_ms_{0};
};

}  // namespace suzu::win::server
