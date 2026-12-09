#pragma once

#include <cstdint>

#include "key_translator.h"

namespace suzu::win::tip {

// Pure keystroke policy for the TSF key event sink. It never talks to the
// server: the OnTestKeyDown question only reads local state, so TSF may call it
// any number of times (or never follow it with OnKeyDown) without changing
// what Rime sees.
//
// Shift 松开是例外：控制台（conhost、Windows Terminal）里 TSF 的按键回调与普通
// 程序不同，OnTestKeyUp 之后不一定有 OnKeyUp，Shift 按下也不一定送到。所以单按
// Shift 的判定不依赖看到 Shift 按下，切换在 OnTestKeyUp 与 OnKeyUp 中先到的那个里
// 做，同一次松开的后一个回调只报告同样的结果（与小狼毫 WeaselTSF 的做法一致）。
class KeyFlow {
 public:
  // True for Shift/Ctrl/Alt/Win/CapsLock and similar keys that are never
  // eaten on key down.
  static bool IsModifierKey(uint32_t vk) noexcept;

  // True when the key is plain text input (letters, digits, punctuation).
  static bool IsPrintableKeysym(int32_t keycode) noexcept;

  // OnTestKeyDown: should the TIP claim this key? No side effects on Rime.
  // Also tracks (locally, idempotently) whether Shift is being used as a
  // chord, so a later Shift release knows whether it was a lone tap.
  bool TestKeyDown(const KeyStateInput& ks, const TranslatedKey& tk) noexcept;

  enum class ShiftUp {
    kPass,    // 不是单按 Shift 的松开：交给应用
    kToggle,  // 单按 Shift：调用方把 Shift 按下+松开发给 Rime，再 SetShiftUpEaten
    kDone,    // 这次松开已经处理过（OnTestKeyUp 之后的 OnKeyUp）：回报 shift_up_eaten()
  };
  // OnTestKeyUp 与 OnKeyUp 都调用。event_time 区分同一次松开的两个回调与下一次松开
  // （取 GetMessageTime），now_ms 是单调时钟，用来让判重最多持续 1 秒。
  ShiftUp OnKeyUp(const KeyStateInput& ks, uint32_t event_time,
                  uint64_t now_ms) noexcept;
  void SetShiftUpEaten(bool eaten) noexcept { shift_up_eaten_ = eaten; }
  bool shift_up_eaten() const noexcept { return shift_up_eaten_; }

  // Updates the mirror of Rime state from a server snapshot.
  void OnSnapshot(bool composing, bool ascii_mode) noexcept;

  // The host ended our composition (ITfCompositionSink). Rime still holds
  // the old input; the next real key must first clear it on the server.
  void OnCompositionTerminated() noexcept;

  // Returns true once after OnCompositionTerminated.
  bool TakeClearPending() noexcept;

  // Focus moved or the server connection was reset: forget mirrored state.
  // shift_held：此刻 Shift 是否按着；按着就不把这次松开当作单按。
  void Reset(bool shift_held = false) noexcept;

  bool composing() const noexcept { return composing_; }
  bool ascii_mode() const noexcept { return ascii_mode_; }
  // 只供诊断日志读：单按 Shift 的判定状态。
  uint32_t shift_down_vk() const noexcept { return shift_down_vk_; }
  bool shift_chord() const noexcept { return shift_chord_; }

 private:
  bool composing_ = false;
  bool ascii_mode_ = false;
  bool clear_pending_ = false;
  // 看到了还没松开的 Shift 按下（控制台里可能看不到，判定不依赖它）。
  uint32_t shift_down_vk_ = 0;
  // Shift 按着期间有别的键或修饰键按下：这次松开不是单按。
  bool shift_chord_ = false;
  // 最近一次已处理的 Shift 松开，用于让同一次松开的第二个回调不再切换。
  bool shift_up_handled_ = false;
  uint32_t shift_up_vk_ = 0;
  uint32_t shift_up_time_ = 0;
  uint64_t shift_up_at_ms_ = 0;
  bool shift_up_eaten_ = false;
};

}  // namespace suzu::win::tip
