#include "ctrl_tap.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

bool CtrlTap::IsCtrlKey(uint32_t vk) noexcept {
  return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
}

bool CtrlTap::OnKeyDown(const KeyStateInput& ks, bool repeat, uint64_t now_ms) noexcept {
  if (!IsCtrlKey(ks.vk)) {
    used_ = true;
    return false;
  }
  const bool others = ks.shift || ks.alt || ks.win;
  if (down_vk_ == 0) {
    // 只看到自动重复：按下时焦点还在别处，不知道按了多久
    if (repeat) return false;
    down_vk_ = ks.vk;
    down_at_ms_ = now_ms;
    used_ = others;
    return true;
  }
  if (ks.vk != down_vk_ || others) used_ = true;
  return false;
}

bool CtrlTap::OnKeyUp(const KeyStateInput& ks, uint64_t now_ms, bool other_input) noexcept {
  // 别的键的松开不算：打字快时，上一个字母键常在按下 Ctrl 之后才松开
  if (!IsCtrlKey(ks.vk)) return false;
  const bool tap = down_vk_ != 0 && !used_ && !other_input && !ks.shift && !ks.alt && !ks.win &&
                   now_ms - down_at_ms_ <= kTapMs;
  Reset();
  return tap;
}

}  // namespace suzu::win::tip
