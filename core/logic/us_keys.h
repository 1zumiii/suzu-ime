// 美式键位上同一个键的两种写法换成不按 Shift 的那个：'#' 与 '3'、'~' 与 '`'、'D' 与 'd'。
// 前端送来的和设置页录下的写法不一定相同（Windows 的 TIP 送 '#'，设置页录成 3；macOS 录成 numbersign），
// 带 Shift 的组合键按换算后的键比较，两种写法都认。
#pragma once

namespace suzu::logic {

inline int unshift_us(int keycode) {
    if (keycode >= 'A' && keycode <= 'Z') return keycode - 'A' + 'a';
    if (keycode < 0x21 || keycode > 0x7e) return keycode;
    constexpr char kShifted[] = "!@#$%^&*()_+{}|:\"<>?~";
    constexpr char kPlain[] = "1234567890-=[]\\;',./`";
    for (int i = 0; kShifted[i] != 0; i++)
        if (kShifted[i] == keycode) return kPlain[i];
    return keycode;
}

}  // namespace suzu::logic
