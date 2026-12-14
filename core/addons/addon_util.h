// core/addons 内部公共小工具：零分配去空格、X11/Rime 按键解析、原子写盘、命名空间拆分。
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "logic/files.h"
#include "pipeline/stage.h"

namespace suzu::addons {

// 若 s 不含空格直接返回 s（零分配）；含空格时写入复用缓冲 buf 并返回其视图。
inline std::string_view strip_spaces(std::string_view s, std::string & buf) {
    if (s.find(' ') == std::string_view::npos) return s;
    buf.clear();
    buf.reserve(s.size());
    for (char c : s) {
        if (c != ' ') buf.push_back(c);
    }
    return buf;
}

// 拆分 "tool@ns" -> {base="tool", ns="ns"}；不含 '@' 时 ns 为空。
inline std::pair<std::string_view, std::string_view> split_name_ns(std::string_view name) {
    auto pos = name.find('@');
    if (pos == std::string_view::npos) return {name, {}};
    return {name.substr(0, pos), name.substr(pos + 1)};
}

// ------------------------------------------------------------------ Rime/X11 KeySpec
// 与 librime key_table.h 对齐的修饰键掩码
constexpr int kShiftMask   = 1 << 0;
constexpr int kLockMask    = 1 << 1;
constexpr int kControlMask = 1 << 2;
constexpr int kAltMask     = 1 << 3;
constexpr int kSuperMask   = 1 << 26;
constexpr int kReleaseMask = 1 << 30;
constexpr int kModifierMask = kShiftMask | kControlMask | kAltMask | kSuperMask | kReleaseMask;

// 按住 Shift 时，美式键位上同一个键的两种写法换成不按 Shift 的那个：'#' 与 '3'、'~' 与 '`'、'D' 与 'd'。
// 前端送来的和设置页录下的写法不一定相同（Windows 的 TIP 送 '#'，设置页录成 3；macOS 录成 numbersign），
// 带 Shift 的组合键按换算后的键比较，两种写法都认。
inline int unshift_us(int keycode) {
    if (keycode >= 'A' && keycode <= 'Z') return keycode - 'A' + 'a';
    if (keycode < 0x21 || keycode > 0x7e) return keycode;
    static constexpr char kShifted[] = "!@#$%^&*()_+{}|:\"<>?~";
    static constexpr char kPlain[] = "1234567890-=[]\\;',./`";
    for (int i = 0; kShifted[i] != 0; i++)
        if (kShifted[i] == keycode) return kPlain[i];
    return keycode;
}

struct KeySpec {
    int keycode = 0;
    int mask = 0;
    bool valid = false;

    bool matches(const pipeline::KeyEvent & ev) const {
        if (!valid) return false;
        if ((ev.mask & kModifierMask) != mask) return false;
        if (ev.keycode == keycode) return true;
        if ((mask & kShiftMask) != 0) return unshift_us(ev.keycode) == unshift_us(keycode);
        return false;
    }
};

inline int keysym_from_name(std::string_view s) {
    if (s.size() == 1) {
        unsigned char c = static_cast<unsigned char>(s[0]);
        if (c >= 0x20 && c <= 0x7e) return static_cast<int>(c);
    }
    if (s == "space") return 0x0020;
    if (s == "exclam") return 0x0021;
    if (s == "quotedbl") return 0x0022;
    if (s == "numbersign") return 0x0023;
    if (s == "dollar") return 0x0024;
    if (s == "percent") return 0x0025;
    if (s == "ampersand") return 0x0026;
    if (s == "apostrophe") return 0x0027;
    if (s == "parenleft") return 0x0028;
    if (s == "parenright") return 0x0029;
    if (s == "asterisk") return 0x002a;
    if (s == "plus") return 0x002b;
    if (s == "comma") return 0x002c;
    if (s == "minus") return 0x002d;
    if (s == "period") return 0x002e;
    if (s == "slash") return 0x002f;
    if (s == "colon") return 0x003a;
    if (s == "semicolon") return 0x003b;
    if (s == "less") return 0x003c;
    if (s == "equal") return 0x003d;
    if (s == "greater") return 0x003e;
    if (s == "question") return 0x003f;
    if (s == "at") return 0x0040;
    if (s == "bracketleft") return 0x005b;
    if (s == "backslash") return 0x005c;
    if (s == "bracketright") return 0x005d;
    if (s == "asciicircum") return 0x005e;
    if (s == "underscore") return 0x005f;
    if (s == "grave") return 0x0060;
    if (s == "braceleft") return 0x007b;
    if (s == "bar") return 0x007c;
    if (s == "braceright") return 0x007d;
    if (s == "asciitilde") return 0x007e;
    if (s == "BackSpace") return 0xff08;
    if (s == "Tab") return 0xff09;
    if (s == "Return") return 0xff0d;
    if (s == "Escape") return 0xff1b;
    if (s == "Delete") return 0xffff;
    if (s == "Home") return 0xff50;
    if (s == "Left") return 0xff51;
    if (s == "Up") return 0xff52;
    if (s == "Right") return 0xff53;
    if (s == "Down") return 0xff54;
    if (s == "Page_Up") return 0xff55;
    if (s == "Page_Down") return 0xff56;
    if (s == "End") return 0xff57;
    if (s == "F1") return 0xffbe;
    if (s == "F2") return 0xffbf;
    if (s == "F3") return 0xffc0;
    if (s == "F4") return 0xffc1;
    if (s == "F5") return 0xffc2;
    if (s == "F6") return 0xffc3;
    if (s == "F7") return 0xffc4;
    if (s == "F8") return 0xffc5;
    if (s == "F9") return 0xffc6;
    if (s == "F10") return 0xffc7;
    if (s == "F11") return 0xffc8;
    if (s == "F12") return 0xffc9;
    return 0;
}

// 解析 Rime 按键串，如 "Control+d"、"Control+Shift+5"、"bracketleft"、"Release+a"
inline KeySpec parse_key_spec(std::string_view repr) {
    KeySpec ks;
    if (repr.empty()) return ks;
    // 兼容 "{Control+d}" 写法
    if (repr.size() >= 2 && repr.front() == '{' && repr.back() == '}') {
        repr = repr.substr(1, repr.size() - 2);
    }
    size_t start = 0;
    while (start < repr.size()) {
        size_t plus = repr.find('+', start);
        if (plus == std::string_view::npos) {
            std::string_view key = repr.substr(start);
            ks.keycode = keysym_from_name(key);
            ks.valid = (ks.keycode != 0);
            return ks;
        }
        std::string_view mod = repr.substr(start, plus - start);
        if (mod == "Control") ks.mask |= kControlMask;
        else if (mod == "Shift") ks.mask |= kShiftMask;
        else if (mod == "Alt") ks.mask |= kAltMask;
        else if (mod == "Super") ks.mask |= kSuperMask;
        else if (mod == "Release") ks.mask |= kReleaseMask;
        else return KeySpec{};
        start = plus + 1;
    }
    return ks;
}

// ------------------------------------------------------------------ 原子写盘（UTF-8 路径安全）
inline bool write_file_atomic(const std::string & path, const std::string & content) {
    if (path.empty()) return false;
    std::error_code ec;
    auto fs_path = std::filesystem::u8path(path);
    if (fs_path.has_parent_path()) {
        std::filesystem::create_directories(fs_path.parent_path(), ec);
    }
    std::string tmp_path = path + ".tmp";
    {
        std::ofstream ofs(std::filesystem::u8path(tmp_path), std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!ofs.good()) return false;
    }
    return logic::replace_file(tmp_path, path);
}

inline std::string join_path(const std::string & dir, std::string_view rel) {
    if (dir.empty()) return std::string(rel);
    if (dir.back() == '/' || dir.back() == '\\') return dir + std::string(rel);
    return dir + "/" + std::string(rel);
}

}  // namespace suzu::addons
