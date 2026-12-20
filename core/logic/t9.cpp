#include "logic/t9.h"

#include <functional>
#include <vector>

#include "logic/host.h"

namespace suzu::logic::t9 {


char digit_of(char c) {
    // a b c | d e f | g h i | j k l | m n o | p q r s | t u v | w x y z
    static constexpr char kMap[] = "22233344455566677778889999";
    return c >= 'a' && c <= 'z' ? kMap[c - 'a'] : 0;
}

bool is_digit_key(char c) { return c >= '2' && c <= '9'; }

std::string code_of(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (char d = digit_of(c)) out += d;
        else if (is_digit_key(c)) out += c;
    }
    return out;
}

bool active(const ConfigReader & compiled) {
    for (const auto & v : compiled.get_list(kCompiledKey))
        if (v == kCompiledValue) return true;
    return false;
}

bool keys(std::string_view s) {
    bool any = false;
    for (char c : s) {
        if (is_digit_key(c) || (c >= 'a' && c <= 'z')) any = true;
        else if (c != '\'' && c != ' ') return false;
    }
    return any;
}

bool matches(std::string_view seg0, const std::vector<std::vector<std::string>> & sy) {
    std::string seg;
    for (char c : seg0) {
        if (is_digit_key(c)) seg += c;
        else if (c >= 'a' && c <= 'z') seg += c == 'v' ? 'u' : c;
    }
    if (seg.empty()) return false;
    auto same = [](char key, char r) { return key == r || (is_digit_key(key) && digit_of(r) == key); };
    // 记下已经判定对不上的（第几个字，按键位置），避免同一状态反复展开：不记时最坏是指数级
    std::vector<char> failed((sy.size() + 1) * (seg.size() + 1), 0);
    std::function<bool(size_t, size_t)> m = [&](size_t i, size_t pos) -> bool {
        if (i >= sy.size()) return pos == seg.size();
        char & seen = failed[i * (seg.size() + 1) + pos];
        if (seen) return false;
        for (const auto & opt : sy[i]) {
            for (size_t len = 1; len <= opt.size() && pos + len <= seg.size(); len++) {
                if (!same(seg[pos + len - 1], opt[len - 1])) break;
                if (m(i + 1, pos + len)) return true;
            }
        }
        seen = 1;
        return false;
    };
    return m(0, 0);
}

}  // namespace suzu::logic::t9
