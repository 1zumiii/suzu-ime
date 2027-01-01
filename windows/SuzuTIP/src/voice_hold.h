#pragma once

#include <cstdint>

#include "key_translator.h"

namespace suzu::win::tip {

// 从按键里认出“按住说话”的快捷键：单独的修饰键（分左右），或 F 键、组合键。
// 松开由定时器查键盘状态得知，松开时焦点可能已经在别处。
class VoiceHold {
 public:
  static constexpr uint64_t kHoldMs = 400;   // 单独的修饰键要按住这么久，比短按切换中英的上限长
  static constexpr uint64_t kBriefMs = 300;  // 开始听之后这么快就松手，当作误触
  // 开始听写时补按一下的空键，免得松开 Alt 时应用打开菜单栏
  static constexpr uint32_t kBlankVk = 0xE8;

  enum class Down {
    kPass,       // 与语音无关
    kArm,        // 修饰键按下了，等它按够时间
    kBegin,      // 马上开始听，这个键不交给应用
    kSwallow,    // 按住时的重复
    kInterrupt,  // 按住期间碰了别的键
  };

  // mods 是 RegisterHotKey 的 MOD_* 组合。vk 为 0 表示没打开
  void Configure(uint32_t vk, uint32_t mods) noexcept;
  bool enabled() const noexcept { return vk_ != 0; }
  uint32_t vk() const noexcept { return vk_; }
  // 快捷键是单独的修饰键
  bool lone() const noexcept { return IsModifier(vk_); }
  bool down() const noexcept { return down_; }
  void Release() noexcept { down_ = false; }

  // ks.vk 须分左右。repeat 是自动重复
  Down OnKeyDown(const KeyStateInput& ks, bool repeat) noexcept;
  static bool IsModifier(uint32_t vk) noexcept;

 private:
  uint32_t vk_ = 0;
  uint32_t mods_ = 0;
  bool down_ = false;
};

}  // namespace suzu::win::tip
