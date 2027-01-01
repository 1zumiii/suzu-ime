#include "voice/text.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace suzu::voice {

namespace {

const std::u32string kDigits = U"零一二三四五六七八九";
const std::u32string kFillers = U"嗯啊呃哦额唔诶欸";

bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }

// 全角字母、数字与符号换成半角
char32_t narrow(char32_t c) {
    if (c >= 0xFF01 && c <= 0xFF5E) return c - 0xFEE0;
    return c == 0x3000 ? U' ' : c;
}

// 是不是文字（不是标点、符号或空白）
bool is_word(char32_t c) {
    if (c < 0x80) return is_digit(c) || (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z');
    if (c < 0xC0 || c == 0xD7 || c == 0xF7) return false;
    if (c >= 0x2000 && c < 0x2E80) return false;                     // 标点、货币、箭头、数学符号等
    if (c >= 0x3000 && c <= 0x3030 && c != 0x3005 && c != 0x3007) return false;
    if ((c >= 0xFE10 && c <= 0xFE6F) || (c >= 0xFF5F && c <= 0xFF65) || c >= 0xFFE0) return c >= 0x20000;
    return c != 0x30FB;
}

std::u32string read_number(unsigned long n) {
    if (n < 10) return {kDigits[n]};
    static const std::pair<unsigned long, char32_t> kUnits[] = {
        {100000000, U'亿'}, {10000, U'万'}, {1000, U'千'}, {100, U'百'}, {10, U'十'}};
    for (auto [unit, name] : kUnits) {
        if (n < unit) continue;
        const unsigned long q = n / unit, r = n % unit;
        std::u32string s = q == 1 && unit == 10 ? U"" : read_number(q);
        s += name;
        if (r && r < unit / 10) s += U'零';
        return r ? s + read_number(r) : s;
    }
    return {};
}

std::u32string read_digits(const std::u32string & s, bool year) {
    if ((year && s.size() == 4) || s.size() > 8 || s[0] == U'0') {
        std::u32string o;
        for (char32_t c : s) o += kDigits[c - U'0'];
        return o;
    }
    unsigned long n = 0;
    for (char32_t c : s) n = n * 10 + (c - U'0');
    return read_number(n);
}

}  // namespace

std::u32string decode(const std::string & s) {
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        const unsigned char b = (unsigned char)s[i];
        const int n = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (i + n > s.size()) break;
        char32_t c = n == 1 ? b : b & (0xFF >> (n + 1));
        for (int k = 1; k < n; k++) c = c << 6 | ((unsigned char)s[i + k] & 0x3F);
        o += c;
        i += n;
    }
    return o;
}

std::string encode(const std::u32string & s) {
    std::string o;
    for (char32_t c : s) {
        if (c < 0x80) {
            o += (char)c;
        } else if (c < 0x800) {
            o += {(char)(0xC0 | c >> 6), (char)(0x80 | (c & 0x3F))};
        } else if (c < 0x10000) {
            o += {(char)(0xE0 | c >> 12), (char)(0x80 | (c >> 6 & 0x3F)), (char)(0x80 | (c & 0x3F))};
        } else {
            o += {(char)(0xF0 | c >> 18), (char)(0x80 | (c >> 12 & 0x3F)), (char)(0x80 | (c >> 6 & 0x3F)), (char)(0x80 | (c & 0x3F))};
        }
    }
    return o;
}

std::u32string normalize(const std::u32string & raw) {
    std::u32string s;
    for (char32_t c : raw) {
        c = narrow(c);
        s += c >= U'A' && c <= U'Z' ? c + 32 : c;
    }
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        if (!is_digit(s[i])) {
            if (is_word(s[i]) && kFillers.find(s[i]) == std::u32string::npos) o += s[i];
            i++;
            continue;
        }
        std::u32string n;
        for (; i < s.size(); i++) {
            if (is_digit(s[i])) {
                n += s[i];
            } else if (!(s[i] == U',' && i + 3 < s.size() && is_digit(s[i + 1]) && is_digit(s[i + 2]) && is_digit(s[i + 3]))) {
                break;
            }
        }
        if (i < s.size() && s[i] == U'%') {
            o += U"百分之";
            i++;
        }
        o += read_digits(n, i < s.size() && s[i] == U'年');
    }
    return o;
}

std::vector<Unit> split_units(const std::u32string & raw) {
    std::vector<Unit> u;
    std::u32string joined;
    const int n = (int)raw.size();
    for (int i = 0; i < n;) {
        int j = i + 1;
        const bool number = is_digit(narrow(raw[i]));
        if (number) {
            while (j < n && (is_digit(narrow(raw[j])) || raw[j] == U',')) j++;
            if (j < n && raw[j] == U'%') j++;
            if (j < n && raw[j] == U'年') j++;
        }
        for (char32_t c : normalize(raw.substr(i, j - i))) {
            u.push_back({c, i, j, number || !is_han(c)});
            joined += c;
        }
        i = j;
    }
    const std::u32string whole = normalize(raw);
    if (joined != whole) {   // 拆开读与整句读不一致（少见的数字写法）：整句都不动
        u.clear();
        for (char32_t c : whole) u.push_back({c, 0, n, true});
    }
    return u;
}

std::vector<Op> align(const std::u32string & a, const std::u32string & b,
                      const std::function<double(char32_t, char32_t)> & substitution) {
    const int n = (int)a.size(), m = (int)b.size();
    std::vector<double> cost((n + 1) * (m + 1)), sub(n * m);
    auto at = [&](int i, int j) -> double & { return cost[i * (m + 1) + j]; };
    for (int i = 0; i <= n; i++) at(i, 0) = i;
    for (int j = 0; j <= m; j++) at(0, j) = j;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < m; j++) {
            const double c = sub[i * m + j] = a[i] == b[j] ? 0 : substitution(a[i], b[j]);
            at(i + 1, j + 1) = std::min({at(i, j) + c, at(i, j + 1) + 1, at(i + 1, j) + 1});
        }
    }
    std::vector<Op> back;
    for (int i = n, j = m; i || j;) {
        if (i && j && std::fabs(at(i, j) - at(i - 1, j - 1) - sub[(i - 1) * m + j - 1]) < 1e-9) {
            i--, j--;
            if (a[i] != b[j]) back.push_back({i, i + 1, {b[j]}});
        } else if (i && std::fabs(at(i, j) - at(i - 1, j) - 1) < 1e-9) {
            i--;
            back.push_back({i, i + 1, {}});
        } else {
            j--;
            back.push_back({i, i, {b[j]}});
        }
    }
    std::vector<Op> ops;   // 相邻的并成一段
    for (auto it = back.rbegin(); it != back.rend(); ++it) {
        if (!ops.empty() && ops.back().to == it->from) {
            ops.back().to = it->to;
            ops.back().text += it->text;
        } else {
            ops.push_back(*it);
        }
    }
    return ops;
}

std::u32string patch(const std::u32string & raw, const std::vector<Unit> & units, const std::vector<Op> & ops) {
    if (ops.empty()) return raw;
    const int n = (int)units.size();
    std::map<int, std::u32string> replaced, inserted;
    for (const Op & op : ops) {
        const int len = op.to - op.from;
        for (int z = op.from; z < op.to; z++) {
            replaced[z] = z - op.from < (int)op.text.size() ? op.text.substr(z - op.from, 1) : std::u32string();
        }
        if ((int)op.text.size() > len) (len > 0 ? replaced[op.to - 1] : inserted[op.from]) += op.text.substr(len);
    }
    std::u32string o;
    int p = 0;
    for (int z = 0; z < n; z++) {
        const Unit & u = units[z];
        if (u.from >= p) {
            o += raw.substr(p, u.from - p);
            if (auto it = inserted.find(z); it != inserted.end()) o += it->second;
            auto it = replaced.find(z);
            o += it != replaced.end() ? it->second : raw.substr(u.from, u.to - u.from);
        }
        p = std::max(p, u.to);
    }
    if (auto it = inserted.find(n); it != inserted.end()) o += it->second;
    o += raw.substr(p);
    // 删字后可能留下连着的或打头的逗号、顿号
    auto comma = [](char32_t c) { return c == U'，' || c == U'、'; };
    std::u32string t;
    for (char32_t c : o) {
        if (!comma(c) || (!t.empty() && !comma(t.back()))) t += c;
    }
    return t;
}

std::u32string collapse(std::u32string t) {
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t n = 4; n >= 1; n--) {
            for (size_t i = 0; i + 2 * n <= t.size();) {
                if (t.compare(i, n, t, i + n, n) == 0) {
                    t.erase(i, n);
                    changed = true;
                } else {
                    i++;
                }
            }
        }
    }
    return t;
}

int distance(const std::u32string & a, const std::u32string & b) {
    std::vector<int> p(b.size() + 1), q(b.size() + 1);
    for (size_t j = 0; j <= b.size(); j++) p[j] = (int)j;
    for (size_t i = 0; i < a.size(); i++) {
        q[0] = (int)i + 1;
        for (size_t j = 0; j < b.size(); j++) q[j + 1] = std::min({p[j + 1] + 1, q[j] + 1, p[j] + (a[i] != b[j])});
        p.swap(q);
    }
    return p[b.size()];
}

}  // namespace suzu::voice
