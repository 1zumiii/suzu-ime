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
// Caps Lock 按下、Ctrl/Alt 组合键同理（见 OnCapsDown、OnChordDown）。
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

  // 带 Ctrl 或 Alt 的键（组字中也算），以及 F1～F12。随包 default.yaml 的 key_binder 有
  // when: always 的开关（Ctrl+Shift+3 中英标点、Ctrl+Shift+4 简繁），
  // 用户还能在设置页或 *.custom.yaml 里改绑。TIP 不知道生效的配置绑了哪些键，不能写死一张表，
  // 而 TestKeyDown 只看本地状态答不出来。所以和 Caps 按下一样：在 OnTestKeyDown 与 OnKeyDown 中
  // 先到的那个里把键发给 Rime，Rime 处理了才吞，拒绝了就交给应用；同一次按下的后一个回调只报告
  // 同样的结果。测试结果就是 Rime 的实际结果，不会先声明吞掉再回“未处理”（issue #3），
  // Ctrl+C/V/A/Z 等 Rime 不处理的键照旧交给应用。
  enum class ChordDown {
    kNone,  // 不是组合键：按 TestKeyDown 的结果处理
    kSend,  // 调用方把键发给 Rime，再 SetChordEaten(Rime 是否处理了, 是否送到)
    kDone,  // 这次按下已发过：回报 chord_eaten()
  };
  // event_time 取 GetMessageTime，区分同一次按下的两个回调与下一次按下（含自动重复）；
  // now_ms 是单调时钟，让判重最多持续 1 秒。
  ChordDown OnChordDown(const KeyStateInput& ks, const TranslatedKey& tk,
                        uint32_t event_time, uint64_t now_ms) noexcept;
  // 只判断这个键是否属于组合键（无副作用，供按键契约测试用）。
  bool IsChord(const KeyStateInput& ks, const TranslatedKey& tk) const noexcept;
  void SetChordEaten(bool eaten, bool delivered) noexcept {
    chord_eaten_ = eaten;
    chord_counted_ = delivered && !eaten;
  }
  bool chord_eaten() const noexcept { return chord_eaten_; }
  // 这次组合键送到了核心、归应用处理：核心已按它撤回过学习，Ctrl+退格不能再报一次
  bool chord_counted() const noexcept { return chord_counted_; }

  // 组字中 Rime 不处理的组合键。会改选区或文字的键，要先结束组字再交给应用：否则应用全选后，
  // 退格仍归 Rime，写回剩下的拼音时会把选中的已上屏文字一起替换掉。
  // 新服务自己会做（SuzuServer 的 chord_rule.h），回复里已没有组字；这里只在连着旧服务时起作用。
  enum class RefusedChord {
    kKeep,            // 不动选区和文字（复制、保存等）：组字留着，交给应用
    kCancelThenPass,  // 取消组字，再交给应用
    kCancelOnly,      // 撤销：正在打的拼音就是最近一步，取消它就够了，不交给应用
  };
  static RefusedChord OnRefusedChord(const KeyStateInput& ks) noexcept;

  // Shift 按下（自动重复不算）。按住超过 kShiftTapMs，或期间用过鼠标（Shift+点击、拖选），
  // 松开时都不切换，与 Mac 端一致。鼠标不经过按键回调，由调用方查了告诉 OnKeyUp。
  static constexpr uint64_t kShiftTapMs = 350;
  void OnShiftPressed(uint64_t now_ms) noexcept { shift_down_at_ms_ = now_ms; }
  // 看到过这次 Shift 的按下；控制台里可能没有，那时不知道从何时算起，不看时长和鼠标。
  bool shift_press_seen() const noexcept { return shift_down_at_ms_ != 0; }
  // 只有控制台（TF_TMAE_CONSOLE）里，没看到按下的松开也算单按。别的程序里那是取色、剪贴板
  // 一类工具粘贴前补发的松开，或在别处按下的 Shift。
  void SetConsoleHost(bool console) noexcept { console_host_ = console; }

  enum class ShiftUp {
    kPass,    // 不是单按 Shift 的松开：交给应用
    kToggle,  // 单按 Shift：调用方把 Shift 按下+松开发给 Rime，再 SetShiftUpEaten
    kDone,    // 这次松开已经处理过（OnTestKeyUp 之后的 OnKeyUp）：回报 shift_up_eaten()
  };
  // OnTestKeyUp 与 OnKeyUp 都调用。event_time 区分同一次松开的两个回调与下一次松开
  // （取 GetMessageTime），now_ms 是单调时钟，用来让判重最多持续 1 秒。
  ShiftUp OnKeyUp(const KeyStateInput& ks, uint32_t event_time,
                  uint64_t now_ms, bool mouse_used = false) noexcept;
  void SetShiftUpEaten(bool eaten) noexcept { shift_up_eaten_ = eaten; }
  bool shift_up_eaten() const noexcept { return shift_up_eaten_; }

  // Caps Lock 按下。Rime 的 ascii_composer 靠 Caps_Lock 键本身切换中英、清理或上屏组字，
  // 并且 Lock 掩码置位时会拒绝字母、Backspace、Esc、方向键等（good_old_caps_lock 下
  // 连 Caps 键也交还系统）。不把 Caps 键发给 Rime，组字就留在 Rime 里，之后的键全被拒绝
  // （实机：组字时开 Caps，字母和 Backspace 都失灵）。所以和小狼毫（WeaselTSF/KeyEvent.cpp）
  // 一样把这次按下发给 Rime，由生效的配置决定怎么处理组字，不在这里写死。
  // OnTestKeyDown 与 OnKeyDown 都可能先到（严格宿主放行后不再调 OnKeyDown），所以和 Shift
  // 松开一样先到先处理，同一次按下的后一个回调只报告同样的结果。
  enum class CapsDown {
    kPass,  // 不用发给 Rime：自动重复，或我们自己注入的还原按键
    kSend,  // 调用方把 Caps_Lock 发给 Rime，再 SetCapsEaten
    kDone,  // 这次按下已处理过：回报 caps_eaten()
  };
  // repeat：lParam 的“上次按下状态”位，按住不放产生的重复按下。
  CapsDown OnCapsDown(bool repeat, uint32_t event_time, uint64_t now_ms) noexcept;
  // Caps 松开：Rime 吃掉了按下（good_old_caps_lock 为 false 时），松开也不交给应用。
  bool OnCapsUp(uint64_t now_ms) const noexcept;
  void SetCapsEaten(bool eaten) noexcept { caps_eaten_ = eaten; }
  bool caps_eaten() const noexcept { return caps_eaten_; }
  // Rime 吃掉了 Caps 按下，系统却已经翻转了大写状态：调用方注入一次 Caps 点按还原。
  // 注入的按下与松开也会回到本 TIP，此后一小段时间内的 Caps 事件一律忽略。
  void ArmCapsInjectGuard(uint64_t now_ms) noexcept { caps_ignore_until_ms_ = now_ms + 500; }

  // 没看到 Caps 按下（宿主没送、焦点在别处按的）却发现 Caps 已开着而 Rime 仍在中文组字：
  // 补发一次 Caps 按下，让 Rime 与系统状态对上。每次真实的 Caps 事件后最多补一次，
  // 配置里 Caps 不切换中英（noop）时补发也没有效果，不会反复发。
  bool NeedsCapsResync(const KeyStateInput& ks) const noexcept;
  void MarkCapsResynced() noexcept { caps_resynced_ = true; }
  // Caps 按下发给 Rime 时带的修饰键。系统在回调之前已经翻转了大写状态（ks.caps_lock 是
  // 翻转之后的），而 Rime 约定 Caps_Lock 键到达时 Lock 还是按下之前的状态（IBus 的行为，
  // 见 librime ascii_composer.cc 的注释），所以把 Lock 位取反（小狼毫同样处理）。
  // ks 是 Caps 键自己的按键状态。补发（NeedsCapsResync）发的是不带修饰键的 0。
  static int32_t CapsPressModifiers(const KeyStateInput& ks) noexcept;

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
  uint64_t shift_down_at_ms_ = 0;
  bool console_host_ = false;
  // Shift 按着期间有别的键或修饰键按下：这次松开不是单按。
  bool shift_chord_ = false;
  // 最近一次已处理的 Shift 松开，用于让同一次松开的第二个回调不再切换。
  bool shift_up_handled_ = false;
  uint32_t shift_up_vk_ = 0;
  uint32_t shift_up_time_ = 0;
  uint64_t shift_up_at_ms_ = 0;
  bool shift_up_eaten_ = false;
  // 最近一次已处理的 Caps 按下（判重）与 Rime 对它的处理结果。
  bool caps_down_handled_ = false;
  uint32_t caps_down_time_ = 0;
  uint64_t caps_down_at_ms_ = 0;
  bool caps_eaten_ = false;
  uint64_t caps_ignore_until_ms_ = 0;
  bool caps_resynced_ = false;
  // 最近一次发给 Rime 的组合键按下（判重）与 Rime 对它的处理结果。
  bool chord_handled_ = false;
  uint32_t chord_vk_ = 0;
  uint32_t chord_time_ = 0;
  uint64_t chord_at_ms_ = 0;
  bool chord_eaten_ = false;
  bool chord_counted_ = false;
};

}  // namespace suzu::win::tip
