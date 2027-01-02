#include "input_menu_service.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <utility>

#include "suzu_core.h"

namespace suzu::win::server {

namespace {

using protocol::ErrorCode;
using protocol::ExecuteInputMenuCommandResponse;
using protocol::InputMenuAiState;
using protocol::InputMenuCommand;
using protocol::InputMenuExecStatus;
using protocol::InputMenuStateResponse;

bool ResolveOptionCommand(InputMenuCommand cmd,
                          const char*& out_option,
                          bool& out_value) noexcept {
  switch (cmd) {
    case InputMenuCommand::kSetAsciiModeOn:
      out_option = "ascii_mode";
      out_value = true;
      return true;
    case InputMenuCommand::kSetAsciiModeOff:
      out_option = "ascii_mode";
      out_value = false;
      return true;
    case InputMenuCommand::kSetTraditionalOn:
      out_option = "traditionalization";
      out_value = true;
      return true;
    case InputMenuCommand::kSetTraditionalOff:
      out_option = "traditionalization";
      out_value = false;
      return true;
    case InputMenuCommand::kSetAsciiPunctOn:
      out_option = "ascii_punct";
      out_value = true;
      return true;
    case InputMenuCommand::kSetAsciiPunctOff:
      out_option = "ascii_punct";
      out_value = false;
      return true;
    default:
      return false;
  }
}

}  // namespace

InputMenuService::InputMenuService(InputMenuBackend backend,
                                   InputMenuConfig config)
    : backend_(std::move(backend)), config_(config) {}

InputMenuAiState InputMenuService::MapAiState(
    const MenuAiSnapshot& ai) noexcept {
  if (!ai.has_status) return InputMenuAiState::kUnavailable;
  switch (ai.ai_state) {
    case SUZU_AI_READY:
      return InputMenuAiState::kReady;
    case SUZU_AI_LOADING:
      return InputMenuAiState::kLoading;
    case SUZU_AI_DISABLED:
      return InputMenuAiState::kDisabled;
    case SUZU_AI_BUSY:
      return InputMenuAiState::kBusy;
    case SUZU_AI_TRIPPED:
      return ai.trip_reason == SUZU_TRIP_STALLED
                 ? InputMenuAiState::kTrippedStalled
                 : InputMenuAiState::kTripped;
    case SUZU_AI_NO_MODEL:
    default:
      return InputMenuAiState::kNoModel;
  }
}

uint64_t InputMenuService::NowMs() const noexcept {
  return backend_.clock_ms ? backend_.clock_ms() : GetTickCount64();
}

bool InputMenuService::IsDesktopMenuReady() const noexcept {
  return config_.desktop_menu_ready != nullptr &&
         config_.desktop_menu_ready->load(std::memory_order_acquire);
}

bool InputMenuService::TryAcquireCooldown(std::atomic<uint64_t>& last_ms,
                                          uint64_t cooldown_ms) noexcept {
  const uint64_t now = NowMs();
  uint64_t prev = last_ms.load(std::memory_order_relaxed);
  for (;;) {
    if (prev != 0 && now >= prev && (now - prev) < cooldown_ms) {
      return false;
    }
    if (last_ms.compare_exchange_weak(prev, now, std::memory_order_acq_rel,
                                      std::memory_order_relaxed)) {
      return true;
    }
  }
}

ErrorCode InputMenuService::QueryInputMenuState(
    uint64_t session_id,
    InputMenuStateResponse& out) const {
  out = {};
  if (!backend_.query_session_state) return ErrorCode::kServerNotReady;
  MenuSessionState ms{};
  if (!backend_.query_session_state(session_id, ms)) {
    return ErrorCode::kServerNotReady;
  }
  out.has_session = ms.has_session;
  out.ascii_mode = ms.ascii_mode;
  out.traditionalization = ms.traditionalization;
  out.ascii_punct = ms.ascii_punct;
  out.ai_state = MapAiState(ms.ai);

  uint32_t allowed = 0;
  if (ms.has_session) {
    allowed |= protocol::kMenuAllowInputOptions;
  }
  if (IsDesktopMenuReady()) {
    allowed |= protocol::kMenuAllowAiControl;
    if (config_.allow_external_launch) {
      allowed |= protocol::kMenuAllowOpenSettings |
                 protocol::kMenuAllowOpenUserDir;
    }
    if (config_.is_writer) {
      allowed |= protocol::kMenuAllowSync;
    }
  }
  out.allowed_actions = allowed;
  return ErrorCode::kOk;
}

menu::InputMenuViewState InputMenuService::QueryTrayMenuState() const {
  menu::InputMenuViewState view{};
  MenuSessionState ms{};
  if (backend_.query_active_state && backend_.query_active_state(ms)) {
    view.has_session = ms.has_session;
    view.input_options_enabled = ms.has_session;
    view.ascii_mode = ms.ascii_mode;
    view.traditionalization = ms.traditionalization;
    view.ascii_punct = ms.ascii_punct;
    view.ai_state = MapAiState(ms.ai);
  }
  view.allow_ai_control = true;
  view.allow_open_settings = config_.allow_external_launch;
  view.allow_sync = config_.is_writer;
  view.allow_open_user_dir = config_.allow_external_launch;
  return view;
}

ErrorCode InputMenuService::ExecuteInputCommand(
    uint64_t session_id,
    InputMenuCommand cmd,
    ExecuteInputMenuCommandResponse& out) {
  out = {};
  const char* option = nullptr;
  bool value = false;
  if (!protocol::IsInputOptionMenuCommand(cmd) ||
      !ResolveOptionCommand(cmd, option, value)) {
    return ErrorCode::kUnauthorized;
  }
  if (!backend_.set_session_option) {
    out.status = InputMenuExecStatus::kRejected;
    return ErrorCode::kServerNotReady;
  }
  const MenuOptionResult res =
      backend_.set_session_option(session_id, option, value);
  if (res.error != ErrorCode::kOk) {
    out.status = InputMenuExecStatus::kRejected;
    return res.error;
  }
  out.status = InputMenuExecStatus::kApplied;
  out.has_ascii_mode = true;
  out.ascii_mode = res.ascii_mode;
  out.composing = res.composing;
  return ErrorCode::kOk;
}

ErrorCode InputMenuService::ExecuteDesktopCommand(
    InputMenuCommand cmd,
    ExecuteInputMenuCommandResponse& out) {
  out = {};
  if (!protocol::IsDesktopMenuCommand(cmd)) {
    return ErrorCode::kUnauthorized;
  }

  switch (cmd) {
    case InputMenuCommand::kSetAiEnabledOn:
    case InputMenuCommand::kSetAiEnabledOff: {
      if (!TryAcquireCooldown(last_ai_ms_, kAiCooldownMs)) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kOk;
      }
      const bool enable = (cmd == InputMenuCommand::kSetAiEnabledOn);
      const bool ok = backend_.enqueue_set_ai_enabled &&
                      backend_.enqueue_set_ai_enabled(enable);
      out.status =
          ok ? InputMenuExecStatus::kQueued : InputMenuExecStatus::kRejected;
      return ErrorCode::kOk;
    }
    case InputMenuCommand::kRestoreAi: {
      if (!TryAcquireCooldown(last_ai_ms_, kAiCooldownMs)) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kOk;
      }
      if (!backend_.restore_ai_if_tripped) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kServerNotReady;
      }
      const RestoreAiResult res = backend_.restore_ai_if_tripped();
      out.status = res == RestoreAiResult::kRestored
                       ? InputMenuExecStatus::kApplied
                       : InputMenuExecStatus::kRejected;
      return res == RestoreAiResult::kUnavailable ? ErrorCode::kServerNotReady
                                                  : ErrorCode::kOk;
    }
    case InputMenuCommand::kOpenSettings: {
      if (!config_.allow_external_launch ||
          !TryAcquireCooldown(last_settings_ms_, kLaunchCooldownMs)) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kOk;
      }
      const bool ok = backend_.launch_settings && backend_.launch_settings();
      out.status =
          ok ? InputMenuExecStatus::kQueued : InputMenuExecStatus::kRejected;
      return ErrorCode::kOk;
    }
    case InputMenuCommand::kSyncUserData: {
      if (!config_.is_writer ||
          !TryAcquireCooldown(last_sync_ms_, kSyncCooldownMs)) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kOk;
      }
      const bool ok = backend_.enqueue_sync_user_data &&
                      backend_.enqueue_sync_user_data();
      out.status =
          ok ? InputMenuExecStatus::kQueued : InputMenuExecStatus::kRejected;
      return ErrorCode::kOk;
    }
    case InputMenuCommand::kOpenUserDir: {
      if (!config_.allow_external_launch ||
          !TryAcquireCooldown(last_user_dir_ms_, kLaunchCooldownMs)) {
        out.status = InputMenuExecStatus::kRejected;
        return ErrorCode::kOk;
      }
      const bool ok = backend_.launch_user_dir && backend_.launch_user_dir();
      out.status =
          ok ? InputMenuExecStatus::kQueued : InputMenuExecStatus::kRejected;
      return ErrorCode::kOk;
    }
    default:
      return ErrorCode::kUnauthorized;
  }
}

void InputMenuService::ExecuteTrayCommand(InputMenuCommand cmd) {
  const char* option = nullptr;
  bool value = false;
  if (ResolveOptionCommand(cmd, option, value)) {
    if (backend_.set_all_sessions_option) {
      backend_.set_all_sessions_option(option, value);
    }
    return;
  }
  switch (cmd) {
    case InputMenuCommand::kSetAiEnabledOn:
      if (backend_.enqueue_set_ai_enabled) backend_.enqueue_set_ai_enabled(true);
      break;
    case InputMenuCommand::kSetAiEnabledOff:
      if (backend_.enqueue_set_ai_enabled) backend_.enqueue_set_ai_enabled(false);
      break;
    case InputMenuCommand::kRestoreAi:
      if (backend_.restore_ai_if_tripped) (void)backend_.restore_ai_if_tripped();
      break;
    case InputMenuCommand::kOpenSettings:
      if (config_.allow_external_launch && backend_.launch_settings) {
        (void)backend_.launch_settings();
      }
      break;
    case InputMenuCommand::kSyncUserData:
      if (config_.is_writer && backend_.enqueue_sync_user_data) {
        (void)backend_.enqueue_sync_user_data();
      }
      break;
    case InputMenuCommand::kOpenUserDir:
      if (config_.allow_external_launch && backend_.launch_user_dir) {
        (void)backend_.launch_user_dir();
      }
      break;
    default:
      break;
  }
}

}  // namespace suzu::win::server
