#include "key_flow.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

namespace {

bool IsShiftKey(uint32_t vk) noexcept {
  return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

}  // namespace

bool KeyFlow::IsModifierKey(uint32_t vk) noexcept {
  switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
      return true;
    default:
      return false;
  }
}

bool KeyFlow::IsPrintableKeysym(int32_t keycode) noexcept {
  // ASCII and Latin-1 graphic characters, or X11 Unicode keysyms
  // (0x01000000 | code point).
  return (keycode >= 0x21 && keycode <= 0x7E) ||
         (keycode >= 0xA1 && keycode <= 0xFF) ||
         (keycode >= 0x01000100 && keycode <= 0x0110FFFF);
}

bool KeyFlow::TestKeyDown(const KeyStateInput& ks,
                          const TranslatedKey& tk) noexcept {
  if (IsModifierKey(ks.vk)) {
    // A lone Shift tap toggles ascii mode on release; any other modifier
    // cancels it. The key itself always reaches the application.
    if (IsShiftKey(ks.vk) && !ks.ctrl && !ks.alt) {
      shift_pending_vk_ = ks.vk;
    } else {
      shift_pending_vk_ = 0;
    }
    return false;
  }
  // Any non-modifier key between Shift down and up is a chord, not a tap.
  shift_pending_vk_ = 0;

  if (!tk.valid) {
    return false;
  }
  if (composing_) {
    return true;
  }
  if (ks.ctrl || ks.alt || ascii_mode_) {
    return false;
  }
  // 空闲时数字键 Rime 不处理（没有候选可选），交给应用。若在这里声明吞掉，
  // 再在 OnKeyDown 里回“未处理”，WPS 表格编辑框、微信等只认测试结果的宿主
  // 会把这个键丢掉（issue #3）。
  if (tk.keycode >= '0' && tk.keycode <= '9') {
    return false;
  }
  return IsPrintableKeysym(tk.keycode);
}

bool KeyFlow::TestKeyUp(const KeyStateInput& ks) const noexcept {
  return IsShiftKey(ks.vk) && shift_pending_vk_ != 0 && !ks.ctrl && !ks.alt;
}

bool KeyFlow::TakeShiftTap(const KeyStateInput& ks) noexcept {
  const bool tap = TestKeyUp(ks);
  shift_pending_vk_ = 0;
  return tap;
}

void KeyFlow::OnSnapshot(bool composing, bool ascii_mode) noexcept {
  composing_ = composing;
  ascii_mode_ = ascii_mode;
}

void KeyFlow::OnCompositionTerminated() noexcept {
  if (composing_) {
    clear_pending_ = true;
  }
  composing_ = false;
}

bool KeyFlow::TakeClearPending() noexcept {
  const bool pending = clear_pending_;
  clear_pending_ = false;
  return pending;
}

void KeyFlow::Reset() noexcept {
  composing_ = false;
  clear_pending_ = false;
  shift_pending_vk_ = 0;
  // ascii_mode_ is kept: it is a user preference that survives focus changes
  // and is refreshed by the next snapshot from the server.
}

}  // namespace suzu::win::tip
