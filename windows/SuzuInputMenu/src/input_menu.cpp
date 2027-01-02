#include <suzu/win/menu/input_menu.h>

namespace suzu::win::menu {

namespace {

using protocol::InputMenuAiState;
using protocol::InputMenuCommand;

constexpr UINT MenuId(InputMenuCommand cmd) noexcept {
  return static_cast<UINT>(cmd);
}

const wchar_t* AiStatusLabel(InputMenuAiState state) noexcept {
  switch (state) {
    case InputMenuAiState::kReady:
      return L"AI 重排：已就绪";
    case InputMenuAiState::kLoading:
      return L"AI 重排：加载中…";
    case InputMenuAiState::kDisabled:
      return L"AI 重排：已关闭";
    case InputMenuAiState::kBusy:
      return L"AI 重排：已暂停";
    case InputMenuAiState::kTrippedStalled:
      return L"AI 重排：推理无响应";
    case InputMenuAiState::kTripped:
      return L"AI 重排：出错，已暂停";
    case InputMenuAiState::kNoModel:
      return L"AI 重排：未加载";
    case InputMenuAiState::kUnavailable:
    default:
      return L"AI 重排：未就绪";
  }
}

UINT ItemFlags(bool enabled) noexcept {
  return MF_STRING | (enabled ? 0u : MF_GRAYED);
}

}  // namespace

UniqueMenu BuildInputMenu(const InputMenuViewState& state) {
  UniqueMenu menu(CreatePopupMenu());
  if (!menu) return {};

  const bool opts_enabled = state.has_session && state.input_options_enabled;
  AppendMenuW(
      menu.get(), ItemFlags(opts_enabled),
      MenuId(state.ascii_mode ? InputMenuCommand::kSetAsciiModeOff
                              : InputMenuCommand::kSetAsciiModeOn),
      state.ascii_mode ? L"切换为中文输入" : L"切换为英文输入");
  AppendMenuW(
      menu.get(), ItemFlags(opts_enabled),
      MenuId(state.traditionalization ? InputMenuCommand::kSetTraditionalOff
                                      : InputMenuCommand::kSetTraditionalOn),
      state.traditionalization ? L"切换为简体中文" : L"切换为繁体中文");
  AppendMenuW(
      menu.get(), ItemFlags(opts_enabled),
      MenuId(state.ascii_punct ? InputMenuCommand::kSetAsciiPunctOff
                               : InputMenuCommand::kSetAsciiPunctOn),
      state.ascii_punct ? L"切换为中文标点" : L"切换为英文标点");
  AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);

  AppendMenuW(menu.get(), MF_STRING | MF_GRAYED, kAiStatusLabelId,
              AiStatusLabel(state.ai_state));
  if (state.ai_state != InputMenuAiState::kUnavailable) {
    if (state.ai_state == InputMenuAiState::kTripped) {
      AppendMenuW(menu.get(), ItemFlags(state.allow_ai_control),
                  MenuId(InputMenuCommand::kRestoreAi), L"恢复 AI 重排");
    } else if (state.ai_state == InputMenuAiState::kTrippedStalled) {
      AppendMenuW(menu.get(), MF_STRING | MF_GRAYED,
                  MenuId(InputMenuCommand::kRestoreAi), L"AI 推理无响应");
    } else {
      const bool disabled = state.ai_state == InputMenuAiState::kDisabled;
      AppendMenuW(
          menu.get(), ItemFlags(state.allow_ai_control),
          MenuId(disabled ? InputMenuCommand::kSetAiEnabledOn
                          : InputMenuCommand::kSetAiEnabledOff),
          disabled ? L"开启 AI 重排" : L"关闭 AI 重排");
    }
  }
  AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);

  AppendMenuW(menu.get(), ItemFlags(state.allow_open_settings),
              MenuId(InputMenuCommand::kOpenSettings), L"打开 Suzu 设置…");
  AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu.get(), ItemFlags(state.allow_sync),
              MenuId(InputMenuCommand::kSyncUserData), L"同步用户词库");
  AppendMenuW(menu.get(), ItemFlags(state.allow_open_user_dir),
              MenuId(InputMenuCommand::kOpenUserDir), L"打开用户数据目录");

  if (state.allow_open_settings) {
    SetMenuDefaultItem(menu.get(), MenuId(InputMenuCommand::kOpenSettings), FALSE);
  }
  return menu;
}

protocol::InputMenuCommand CommandFromMenuId(UINT id) noexcept {
  if (id >= static_cast<UINT>(InputMenuCommand::kSetAsciiModeOn) &&
      id <= static_cast<UINT>(InputMenuCommand::kOpenUserDir)) {
    return static_cast<InputMenuCommand>(id);
  }
  return InputMenuCommand::kNone;
}

}  // namespace suzu::win::menu
