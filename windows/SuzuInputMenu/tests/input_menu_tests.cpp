#include <suzu/win/menu/input_menu.h>

#include <cstdio>
#include <string>

namespace {

using namespace suzu::win::menu;
using namespace suzu::win::protocol;

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++g_failures;
  }
}

std::wstring LabelAt(HMENU menu, int pos) {
  wchar_t buf[128]{};
  GetMenuStringW(menu, static_cast<UINT>(pos), buf, 128, MF_BYPOSITION);
  return std::wstring(buf);
}

bool IsGrayedAt(HMENU menu, int pos) {
  const UINT st = GetMenuState(menu, static_cast<UINT>(pos), MF_BYPOSITION);
  return st != static_cast<UINT>(-1) && (st & MF_GRAYED) != 0;
}

}  // namespace

int main() {
  // 1. Default empty state (no session, AI unavailable, desktop disallowed).
  {
    UniqueMenu menu = BuildInputMenu({});
    Check(static_cast<bool>(menu), "empty state builds menu");
    Check(GetMenuItemCount(menu.get()) == 10, "empty menu has 10 items (without AI action)");
    Check(LabelAt(menu.get(), 0) == L"切换为英文输入", "ascii label when Chinese");
    Check(IsGrayedAt(menu.get(), 0) && IsGrayedAt(menu.get(), 1) && IsGrayedAt(menu.get(), 2),
          "input options grayed without session");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 0)) == InputMenuCommand::kSetAsciiModeOn,
          "ascii command targets explicit on");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 1)) == InputMenuCommand::kSetTraditionalOn,
          "traditional command targets explicit on");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 2)) == InputMenuCommand::kSetAsciiPunctOn,
          "punct command targets explicit on");
    Check(LabelAt(menu.get(), 4) == L"AI 重排：未就绪" && IsGrayedAt(menu.get(), 4),
          "AI unavailable label is grayed");
    Check(IsGrayedAt(menu.get(), 6), "settings grayed when disallowed");
    Check(GetMenuDefaultItem(menu.get(), FALSE, 0) == static_cast<UINT>(-1),
          "default item NOT set when settings is grayed");
    Check(IsGrayedAt(menu.get(), 8) && IsGrayedAt(menu.get(), 9),
          "sync and user dir grayed when disallowed");
  }

  // 2. Active desktop session, ready AI, all actions enabled.
  {
    InputMenuViewState st{};
    st.has_session = true;
    st.input_options_enabled = true;
    st.ascii_mode = true;
    st.traditionalization = true;
    st.ascii_punct = true;
    st.ai_state = InputMenuAiState::kReady;
    st.allow_ai_control = true;
    st.allow_open_settings = true;
    st.allow_sync = true;
    st.allow_open_user_dir = true;
    UniqueMenu menu = BuildInputMenu(st);
    Check(static_cast<bool>(menu), "desktop menu builds");
    Check(GetMenuItemCount(menu.get()) == 11, "menu has 11 items with AI action");
    Check(LabelAt(menu.get(), 0) == L"切换为中文输入" && !IsGrayedAt(menu.get(), 0),
          "ascii label flips and is enabled");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 0)) == InputMenuCommand::kSetAsciiModeOff,
          "ascii command targets explicit off");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 1)) == InputMenuCommand::kSetTraditionalOff,
          "traditional command targets explicit off");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 2)) == InputMenuCommand::kSetAsciiPunctOff,
          "punct command targets explicit off");
    Check(LabelAt(menu.get(), 4) == L"AI 重排：已就绪" && IsGrayedAt(menu.get(), 4),
          "AI ready label");
    Check(LabelAt(menu.get(), 5) == L"关闭 AI 重排" && !IsGrayedAt(menu.get(), 5),
          "AI disable enabled");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 5)) == InputMenuCommand::kSetAiEnabledOff,
          "AI disable targets explicit off");
    Check(GetMenuDefaultItem(menu.get(), FALSE, 0) ==
              static_cast<UINT>(InputMenuCommand::kOpenSettings),
          "settings is default item when enabled");
    Check(!IsGrayedAt(menu.get(), 7) && !IsGrayedAt(menu.get(), 9) && !IsGrayedAt(menu.get(), 10),
          "desktop actions enabled");
  }

  // 3. Sandboxed + composing session: options disabled, desktop items grayed, no default item.
  {
    InputMenuViewState st{};
    st.has_session = true;
    st.input_options_enabled = false;
    st.ai_state = InputMenuAiState::kDisabled;
    UniqueMenu menu = BuildInputMenu(st);
    Check(IsGrayedAt(menu.get(), 0) && IsGrayedAt(menu.get(), 1) && IsGrayedAt(menu.get(), 2),
          "composing disables input options");
    Check(LabelAt(menu.get(), 5) == L"开启 AI 重排" && IsGrayedAt(menu.get(), 5),
          "sandboxed disables AI enable");
    Check(CommandFromMenuId(GetMenuItemID(menu.get(), 5)) == InputMenuCommand::kSetAiEnabledOn,
          "AI enable targets explicit on");
    Check(IsGrayedAt(menu.get(), 7) && IsGrayedAt(menu.get(), 9) && IsGrayedAt(menu.get(), 10),
          "sandboxed disables desktop actions");
    Check(GetMenuDefaultItem(menu.get(), FALSE, 0) == static_cast<UINT>(-1),
          "no default item when sandboxed");
  }

  // 4. Tripped vs stalled AI recovery.
  {
    InputMenuViewState st{};
    st.ai_state = InputMenuAiState::kTripped;
    st.allow_ai_control = true;
    UniqueMenu tripped = BuildInputMenu(st);
    Check(LabelAt(tripped.get(), 5) == L"恢复 AI 重排" && !IsGrayedAt(tripped.get(), 5),
          "tripped AI offers enabled restore");
    Check(CommandFromMenuId(GetMenuItemID(tripped.get(), 5)) == InputMenuCommand::kRestoreAi,
          "restore command mapped");

    st.ai_state = InputMenuAiState::kTrippedStalled;
    UniqueMenu stalled = BuildInputMenu(st);
    Check(LabelAt(stalled.get(), 4) == L"AI 重排：推理无响应", "stalled label");
    Check(LabelAt(stalled.get(), 5) == L"AI 推理无响应" && IsGrayedAt(stalled.get(), 5),
          "stalled restore stays grayed even with allow_ai_control");
  }

  Check(CommandFromMenuId(0) == InputMenuCommand::kNone, "0 maps to kNone");
  Check(CommandFromMenuId(kAiStatusLabelId) == InputMenuCommand::kNone, "label maps to kNone");
  Check(CommandFromMenuId(999) == InputMenuCommand::kNone, "out-of-range maps to kNone");

  if (g_failures > 0) {
    std::fprintf(stderr, "%d input menu test(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("All suzu_win_input_menu_tests passed.\n");
  return 0;
}
