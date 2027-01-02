#pragma once

#include <suzu/win/protocol/messages.h>

namespace suzu::win::menu {

struct InputMenuViewState {
  bool has_session = false;
  bool input_options_enabled = false;
  bool ascii_mode = false;
  bool traditionalization = false;
  bool ascii_punct = false;
  protocol::InputMenuAiState ai_state = protocol::InputMenuAiState::kUnavailable;
  bool allow_ai_control = false;
  bool allow_open_settings = false;
  bool allow_sync = false;
  bool allow_open_user_dir = false;
};

}  // namespace suzu::win::menu
