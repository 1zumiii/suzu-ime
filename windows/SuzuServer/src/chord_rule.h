#pragma once

#include <cstdint>

namespace suzu::win::server {

// 组字中引擎不处理的组合键怎么办。会改选区或文字的键，要先结束组字再交给应用：否则应用全选后，
// 退格仍归引擎，写回剩下的拼音时会把选中的已上屏文字一起替换掉。
// 规则放在服务里：改了重启服务就生效，不用等应用重启换上新的 SuzuTIP.dll。
// TIP 里的 KeyFlow::OnRefusedChord 是同一张表，只在连着旧服务时起作用。
enum class RefusedChord {
  kKeep,            // 不动选区和文字（复制、保存等）：组字留着，交给应用
  kCancelThenPass,  // 取消组字，再交给应用
  kCancelOnly,      // 撤销：正在打的拼音就是最近一步，取消它就够了，不交给应用
};

// keycode、modifiers 是 ProcessKeyRequest 里的 X11 键值与修饰键。
inline RefusedChord RefusedChordRule(int32_t keycode, int32_t modifiers) noexcept {
  constexpr int32_t kShift = 1 << 0, kControl = 1 << 2, kAlt = 1 << 3, kRelease = 1 << 30;
  // 带 Alt 的不管：AltGr 就是 Ctrl+Alt，有的键盘布局用它输入字符。
  if ((modifiers & kControl) == 0 || (modifiers & (kAlt | kRelease)) != 0) return RefusedChord::kKeep;
  // 开着大写锁定时 Ctrl+A 送来的是 'A'，所以字母不分大小写，Shift 只看修饰键。
  if (keycode >= 'A' && keycode <= 'Z') keycode += 'a' - 'A';
  switch (keycode) {
    case 'z':
      return (modifiers & kShift) != 0 ? RefusedChord::kCancelThenPass : RefusedChord::kCancelOnly;
    case 'a':
    case 'v':
    case 'x':
    case 'y':
    case 0xFF50:  // XK_Home
    case 0xFF57:  // XK_End
      return RefusedChord::kCancelThenPass;
    default:
      return RefusedChord::kKeep;
  }
}

}  // namespace suzu::win::server
