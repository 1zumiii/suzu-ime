#include "voice_hold.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

bool VoiceHold::IsModifier(uint32_t vk) noexcept { return vk >= VK_LSHIFT && vk <= VK_RMENU; }

void VoiceHold::Configure(uint32_t vk, uint32_t mods) noexcept {
  if (vk == vk_ && mods == mods_) return;
  vk_ = vk;
  mods_ = mods;
  down_ = false;
}

VoiceHold::Down VoiceHold::OnKeyDown(const KeyStateInput& ks, bool repeat) noexcept {
  if (vk_ == 0 || ks.vk == kBlankVk) return Down::kPass;
  if (ks.vk == vk_ && down_) return lone() ? Down::kPass : Down::kSwallow;
  if (ks.vk != vk_) {
    // 组合键的修饰键会一直重复，先松开它也不要紧
    if (!lone() && IsModifier(ks.vk)) return Down::kPass;
    return Down::kInterrupt;
  }
  if (repeat) return Down::kPass;  // 按下时焦点还在别处
  const uint32_t held = (ks.alt ? MOD_ALT : 0) | (ks.ctrl ? MOD_CONTROL : 0) | (ks.shift ? MOD_SHIFT : 0) |
                        (ks.win ? MOD_WIN : 0);
  if (!lone()) {
    if (held != mods_) return Down::kInterrupt;
    down_ = true;
    return Down::kBegin;
  }
  const uint32_t own = vk_ <= VK_RSHIFT ? MOD_SHIFT : vk_ <= VK_RCONTROL ? MOD_CONTROL : MOD_ALT;
  if ((held & ~own) != 0) return Down::kPass;  // 已经按着别的修饰键，是组合键
  down_ = true;
  return Down::kArm;
}

}  // namespace suzu::win::tip
