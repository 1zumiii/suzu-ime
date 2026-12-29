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
  // 任何按下都开始一个新的按键事件，之前那次 Shift 松开不再需要判重。
  shift_up_handled_ = false;
  if (IsShiftKey(ks.vk)) {
    // A lone Shift tap toggles ascii mode on release. Shift pressed together
    // with Ctrl/Alt/Win, or the other Shift, is a chord. Auto-repeat of the
    // same Shift changes nothing. The key itself always reaches the application.
    if (shift_down_vk_ == 0) {
      shift_down_vk_ = ks.vk;
      shift_chord_ = ks.ctrl || ks.alt || ks.win;
    } else if (ks.vk != shift_down_vk_ || ks.ctrl || ks.alt || ks.win) {
      shift_chord_ = true;
    }
    return false;
  }
  // Any other key (modifier or not) pressed while Shift is held is a chord.
  // ks.shift covers hosts that never showed us the Shift press.
  if (shift_down_vk_ != 0 || ks.shift) {
    shift_chord_ = true;
  }
  if (IsModifierKey(ks.vk)) {
    return false;
  }

  if (!tk.valid) {
    return false;
  }
  if (composing_) {
    return true;
  }
  // Ctrl/Alt 组合键不在这里声明吞掉：调用方先问 OnChordDown，由 Rime 的实际结果决定。
  if (ks.ctrl || ks.alt || ascii_mode_) {
    return false;
  }
  // 空闲时数字键 Rime 不处理（没有候选可选），交给应用。若在这里声明吞掉，
  // 再在 OnKeyDown 里回“未处理”，WPS 表格编辑框、微信等只认测试结果的宿主
  // 会把这个键丢掉（issue #3）。
  if (tk.keycode >= '0' && tk.keycode <= '9') {
    return false;
  }
  // Caps Lock 开着、没在组字：随包配置 good_old_caps_lock: true 下，Rime 拒绝
  // 字母和标点，交给应用按大写输入。同样不能先声明吞掉（issue #3 追报：微信、
  // WPS 表格里 Caps 打不出大写）。组字中开 Caps 时，Caps 按下已发给 Rime（OnCapsDown），
  // 组字被清掉、进入英文，所以这里看到的是不在组字的状态；组字中仍留着 Caps 的情形只有
  // 漏掉了 Caps 按下，TextService 在到这里之前先补发（NeedsCapsResync）。
  // 这条依赖随包配置，由按键契约测试（windows/tests/key_contract）对照真实核心核对。
  if (ks.caps_lock) {
    return false;
  }
  return IsPrintableKeysym(tk.keycode);
}

bool KeyFlow::IsChord(const KeyStateInput& ks,
                      const TranslatedKey& tk) const noexcept {
  // Win 组合键是系统快捷键，Rime 的修饰键里也没有 Win，发过去会被当成不带 Win 的键。
  // F1～F12 不带修饰键也走这条路：设置页能把开关键改成 F 键，其余 F 键 Rime
  // 不处理，照旧交给应用。
  const bool fkey = tk.keycode >= 0xFFBE && tk.keycode <= 0xFFC9;
  return (fkey || ks.ctrl || ks.alt) && !ks.win && tk.valid && !IsModifierKey(ks.vk);
}

KeyFlow::RefusedChord KeyFlow::OnRefusedChord(const KeyStateInput& ks) noexcept {
  if (!ks.ctrl || ks.alt || ks.win) return RefusedChord::kKeep;
  switch (ks.vk) {
    case 'Z':
      return ks.shift ? RefusedChord::kCancelThenPass : RefusedChord::kCancelOnly;
    case 'A':
    case 'V':
    case 'X':
    case 'Y':
    case VK_HOME:
    case VK_END:
      return RefusedChord::kCancelThenPass;
    default:
      return RefusedChord::kKeep;
  }
}

KeyFlow::ChordDown KeyFlow::OnChordDown(const KeyStateInput& ks,
                                        const TranslatedKey& tk,
                                        uint32_t event_time,
                                        uint64_t now_ms) noexcept {
  // 先判重：同一次按下的后一个回调只报告结果。
  if (chord_handled_ && ks.vk == chord_vk_ && event_time == chord_time_ &&
      now_ms - chord_at_ms_ < 1000) {
    return ChordDown::kDone;
  }
  if (!IsChord(ks, tk)) {
    return ChordDown::kNone;
  }
  // 与 TestKeyDown 一样记下按键：Shift 按着时这是组合键，之后的 Shift 松开不算单按。
  shift_up_handled_ = false;
  if (shift_down_vk_ != 0 || ks.shift) {
    shift_chord_ = true;
  }
  chord_handled_ = true;
  chord_vk_ = ks.vk;
  chord_time_ = event_time;
  chord_at_ms_ = now_ms;
  chord_eaten_ = chord_counted_ = false;
  return ChordDown::kSend;
}

KeyFlow::ShiftUp KeyFlow::OnKeyUp(const KeyStateInput& ks,
                                  uint32_t event_time,
                                  uint64_t now_ms,
                                  bool mouse_used) noexcept {
  if (!IsShiftKey(ks.vk)) {
    return ShiftUp::kPass;
  }
  if (shift_up_handled_ && ks.vk == shift_up_vk_ &&
      event_time == shift_up_time_ && now_ms - shift_up_at_ms_ < 1000) {
    return ShiftUp::kDone;
  }
  const bool held = shift_press_seen() && (mouse_used || now_ms - shift_down_at_ms_ > kShiftTapMs);
  const bool known = shift_down_vk_ != 0 || console_host_;
  const bool tap = known && !shift_chord_ && !held && !ks.ctrl && !ks.alt && !ks.win;
  shift_down_vk_ = 0;
  shift_down_at_ms_ = 0;
  shift_chord_ = false;
  shift_up_handled_ = true;
  shift_up_vk_ = ks.vk;
  shift_up_time_ = event_time;
  shift_up_at_ms_ = now_ms;
  shift_up_eaten_ = false;
  return tap ? ShiftUp::kToggle : ShiftUp::kDone;
}

KeyFlow::CapsDown KeyFlow::OnCapsDown(bool repeat, uint32_t event_time,
                                      uint64_t now_ms) noexcept {
  if (now_ms < caps_ignore_until_ms_) {
    return CapsDown::kPass;
  }
  if (repeat) {
    return caps_down_handled_ ? CapsDown::kDone : CapsDown::kPass;
  }
  if (caps_down_handled_ && event_time == caps_down_time_ &&
      now_ms - caps_down_at_ms_ < 1000) {
    return CapsDown::kDone;
  }
  caps_down_handled_ = true;
  caps_down_time_ = event_time;
  caps_down_at_ms_ = now_ms;
  caps_eaten_ = false;
  caps_resynced_ = false;
  return CapsDown::kSend;
}

bool KeyFlow::OnCapsUp(uint64_t now_ms) const noexcept {
  if (now_ms < caps_ignore_until_ms_) {
    return false;
  }
  return caps_eaten_;
}

bool KeyFlow::NeedsCapsResync(const KeyStateInput& ks) const noexcept {
  return composing_ && ks.caps_lock && !ascii_mode_ && !caps_resynced_;
}

int32_t KeyFlow::CapsPressModifiers(const KeyStateInput& ks) noexcept {
  return TranslateVirtualKey(ks).modifiers ^ kRimeLockMask;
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

void KeyFlow::Reset(bool shift_held) noexcept {
  composing_ = false;
  clear_pending_ = false;
  shift_down_vk_ = 0;
  shift_down_at_ms_ = 0;
  shift_chord_ = shift_held;
  shift_up_handled_ = false;
  caps_down_handled_ = false;
  caps_eaten_ = false;
  caps_resynced_ = false;
  chord_handled_ = false;
  chord_eaten_ = chord_counted_ = false;
  // ascii_mode_ is kept: it is a user preference that survives focus changes
  // and is refreshed by the next snapshot from the server.
}

}  // namespace suzu::win::tip
