// 按键串的 ASCII 字符类判断（等价于原 Lua 里的几个 ^[...]+$ 模式）
#pragma once
#include <string>

namespace suzu::logic {

inline bool lower_alpha_quote_space(const std::string & s) {   // ^[a-z' ]+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || c == '\'' || c == ' ')) return false;
    return true;
}
inline bool lower_alpha_quote(const std::string & s) {          // ^[a-z']+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || c == '\'')) return false;
    return true;
}
inline bool alpha_quote(const std::string & s) {                // ^[%a']+$
    if (s.empty()) return false;
    for (char c : s) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'')) return false;
    return true;
}
inline bool has_upper(const std::string & s) {
    for (char c : s) if (c >= 'A' && c <= 'Z') return true;
    return false;
}
inline bool has_alpha(const std::string & s) {
    for (char c : s) if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    return false;
}

}  // namespace suzu::logic
