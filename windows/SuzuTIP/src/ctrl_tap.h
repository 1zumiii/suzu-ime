#pragma once

#include <cstdint>

#include "key_translator.h"

namespace suzu::win::tip {

// 单独短按 Ctrl 切换中英的判定。只在设置里把切换键改成 Ctrl 时才用（快照的 ctrl_switch），
// 平时不跟踪 Ctrl。规则与 KeyFlow 的单按 Shift 相同：按下到松开之间没有别的键和鼠标，
// 时长不超过 kTapMs。键本身总是交给应用。
//
// 与 Shift 不同，没看到按下的松开一律不算：Ctrl 常与别的程序拦下的快捷键一起用。
// AltGr 会先带出一个左 Ctrl，再按下右 Alt；松开时也是 Ctrl 在前，那时 Alt 还按着，所以不算单按。
class CtrlTap {
 public:
  static constexpr uint64_t kTapMs = 350;
  static bool IsCtrlKey(uint32_t vk) noexcept;

  // 每个按下都调用（含修饰键），同一次按下的两个回调与自动重复可以重复调用。
  // 返回 true：这是新按下的 Ctrl，调用方开始留意滚轮与点击。
  bool OnKeyDown(const KeyStateInput& ks, bool repeat, uint64_t now_ms) noexcept;
  // OnTestKeyUp 与 OnKeyUp 都调用。返回 true：单按 Ctrl，调用方发给服务。只有先到的回调会返回 true。
  // other_input：按着期间滚过滚轮、点过鼠标，或有没经过按键回调的键。
  bool OnKeyUp(const KeyStateInput& ks, uint64_t now_ms, bool other_input) noexcept;
  void Reset() noexcept { down_vk_ = 0; used_ = false; }
  bool pending() const noexcept { return down_vk_ != 0; }

 private:
  uint32_t down_vk_ = 0;  // 看到了还没松开的 Ctrl
  uint64_t down_at_ms_ = 0;
  bool used_ = false;     // 按着期间有别的键
};

}  // namespace suzu::win::tip
