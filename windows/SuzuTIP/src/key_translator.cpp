#include "key_translator.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

TranslatedKey TranslateVirtualKey(const KeyStateInput& input) noexcept {
  TranslatedKey out;
  if (input.shift) out.modifiers |= kRimeShiftMask;
  if (input.caps_lock) out.modifiers |= kRimeLockMask;
  if (input.ctrl) out.modifiers |= kRimeControlMask;
  if (input.alt) out.modifiers |= kRimeAltMask;
  if (input.key_up) out.modifiers |= kRimeReleaseMask;

  const uint32_t vk = input.vk;
  // Letters A-Z
  if (vk >= 'A' && vk <= 'Z') {
    const bool upper = input.shift ^ input.caps_lock;
    out.keycode = static_cast<int32_t>(upper ? vk : (vk - 'A' + 'a'));
    out.valid = true;
    return out;
  }

  // Digits 0-9 (with US Shift punctuation)
  if (vk >= '0' && vk <= '9') {
    static constexpr char kShiftedDigits[10] = {')', '!', '@', '#', '$',
                                                '%', '^', '&', '*', '('};
    out.keycode = input.shift ? static_cast<int32_t>(kShiftedDigits[vk - '0'])
                              : static_cast<int32_t>(vk);
    out.valid = true;
    return out;
  }

  // F1～F12：方案菜单（F4）与设置页里可改的快捷键会用到
  if (vk >= VK_F1 && vk <= VK_F12) {
    out.keycode = static_cast<int32_t>(0xFFBE + (vk - VK_F1));  // XK_F1
    out.valid = true;
    return out;
  }

  switch (vk) {
    case VK_BACK:
      out.keycode = 0xFF08;  // XK_BackSpace
      out.valid = true;
      return out;
    case VK_TAB:
      out.keycode = 0xFF09;  // XK_Tab
      out.valid = true;
      return out;
    case VK_RETURN:
      out.keycode = 0xFF0D;  // XK_Return
      out.valid = true;
      return out;
    case VK_ESCAPE:
      out.keycode = 0xFF1B;  // XK_Escape
      out.valid = true;
      return out;
    case VK_SPACE:
      out.keycode = 0x0020;  // XK_space
      out.valid = true;
      return out;
    case VK_PRIOR:
      out.keycode = 0xFF55;  // XK_Page_Up
      out.valid = true;
      return out;
    case VK_NEXT:
      out.keycode = 0xFF56;  // XK_Page_Down
      out.valid = true;
      return out;
    case VK_END:
      out.keycode = 0xFF57;  // XK_End
      out.valid = true;
      return out;
    case VK_HOME:
      out.keycode = 0xFF50;  // XK_Home
      out.valid = true;
      return out;
    case VK_LEFT:
      out.keycode = 0xFF51;  // XK_Left
      out.valid = true;
      return out;
    case VK_UP:
      out.keycode = 0xFF52;  // XK_Up
      out.valid = true;
      return out;
    case VK_RIGHT:
      out.keycode = 0xFF53;  // XK_Right
      out.valid = true;
      return out;
    case VK_DOWN:
      out.keycode = 0xFF54;  // XK_Down
      out.valid = true;
      return out;
    case VK_DELETE:
      out.keycode = 0xFFFF;  // XK_Delete
      out.valid = true;
      return out;
    case VK_LSHIFT:
    case VK_SHIFT:
      out.keycode = 0xFFE1;  // XK_Shift_L
      out.valid = true;
      return out;
    case VK_RSHIFT:
      out.keycode = 0xFFE2;  // XK_Shift_R
      out.valid = true;
      return out;
    case VK_LCONTROL:
    case VK_CONTROL:
      out.keycode = 0xFFE3;  // XK_Control_L
      out.valid = true;
      return out;
    case VK_RCONTROL:
      out.keycode = 0xFFE4;  // XK_Control_R
      out.valid = true;
      return out;
    case VK_CAPITAL:
      out.keycode = 0xFFE5;  // XK_Caps_Lock
      out.valid = true;
      return out;
    case VK_OEM_1:
      out.keycode = input.shift ? ':' : ';';
      out.valid = true;
      return out;
    case VK_OEM_PLUS:
      out.keycode = input.shift ? '+' : '=';
      out.valid = true;
      return out;
    case VK_OEM_COMMA:
      out.keycode = input.shift ? '<' : ',';
      out.valid = true;
      return out;
    case VK_OEM_MINUS:
      out.keycode = input.shift ? '_' : '-';
      out.valid = true;
      return out;
    case VK_OEM_PERIOD:
      out.keycode = input.shift ? '>' : '.';
      out.valid = true;
      return out;
    case VK_OEM_2:
      out.keycode = input.shift ? '?' : '/';
      out.valid = true;
      return out;
    case VK_OEM_3:
      out.keycode = input.shift ? '~' : '`';
      out.valid = true;
      return out;
    case VK_OEM_4:
      out.keycode = input.shift ? '{' : '[';
      out.valid = true;
      return out;
    case VK_OEM_5:
      out.keycode = input.shift ? '|' : '\\';
      out.valid = true;
      return out;
    case VK_OEM_6:
      out.keycode = input.shift ? '}' : ']';
      out.valid = true;
      return out;
    case VK_OEM_7:
      out.keycode = input.shift ? '"' : '\'';
      out.valid = true;
      return out;
    default:
      return out;
  }
}

TranslatedKey TranslateVirtualKeyWithLayout(const KeyStateInput& input,
                                            uint32_t scan_code,
                                            void* keyboard_layout) noexcept {
  TranslatedKey fallback = TranslateVirtualKey(input);
  const uint32_t vk = input.vk;
  const bool printable_vk = (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
                            (vk >= VK_OEM_1 && vk <= VK_OEM_3) ||
                            (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102;
  if (!printable_vk || input.ctrl || input.alt) {
    return fallback;
  }

  BYTE state[256] = {};
  if (input.shift) {
    state[VK_SHIFT] = 0x80;
  }
  if (input.caps_lock) {
    state[VK_CAPITAL] = 0x01;
  }
  HKL hkl = keyboard_layout != nullptr ? static_cast<HKL>(keyboard_layout)
                                       : GetKeyboardLayout(0);
  wchar_t buf[4] = {};
  // Flag 0x4: do not change the keyboard (dead-key) state (Windows 10 1607+).
  const int n = ToUnicodeEx(vk, scan_code, state, buf, 4, 0x4, hkl);
  if (n != 1) {
    return fallback;  // dead key, ligature or no character
  }
  const wchar_t ch = buf[0];
  if (ch < 0x20 || (ch >= 0xD800 && ch <= 0xDFFF)) {
    return fallback;
  }
  TranslatedKey out = fallback;
  // X11 keysyms: Latin-1 maps to itself, everything else uses 0x01000000 | U.
  out.keycode = ch < 0x100 ? static_cast<int32_t>(ch)
                           : static_cast<int32_t>(0x01000000u | ch);
  out.valid = true;
  return out;
}

}  // namespace suzu::win::tip
