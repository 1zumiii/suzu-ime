#pragma once

#include <cstdint>

namespace suzu::win::tip {

// Rime / X11 modifier bitmasks.
inline constexpr int32_t kRimeShiftMask = 1 << 0;
inline constexpr int32_t kRimeLockMask = 1 << 1;
inline constexpr int32_t kRimeControlMask = 1 << 2;
inline constexpr int32_t kRimeAltMask = 1 << 3;
inline constexpr int32_t kRimeReleaseMask = 1 << 30;

struct KeyStateInput {
  uint32_t vk = 0;
  bool shift = false;
  bool ctrl = false;
  bool alt = false;
  bool caps_lock = false;
  bool key_up = false;
  bool win = false;  // 左或右 Win 键按着（放在最后，不打乱聚合初始化的顺序）
};

struct TranslatedKey {
  int32_t keycode = 0;
  int32_t modifiers = 0;
  bool valid = false;
};

// Pure translation from Win32 Virtual-Key + modifier booleans to X11/Rime keysym.
// Printable keys use the US layout; it is the fallback when the active layout
// gives no single character.
TranslatedKey TranslateVirtualKey(const KeyStateInput& input) noexcept;

// Same, but printable keys (without Ctrl/Alt) take their character from the
// given keyboard layout (an HKL; nullptr means the calling thread's layout).
// Dead keys and keys that produce no character fall back to
// TranslateVirtualKey. Does not change the thread's dead-key state.
TranslatedKey TranslateVirtualKeyWithLayout(const KeyStateInput& input,
                                            uint32_t scan_code,
                                            void* keyboard_layout) noexcept;

}  // namespace suzu::win::tip
