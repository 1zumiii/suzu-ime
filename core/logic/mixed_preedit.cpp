#include "logic/mixed_preedit.h"

#include <algorithm>
#include <set>
#include <utility>

#include "logic/utf8.h"

namespace suzu::logic {

namespace {

struct Token {
    bool han = false;
    std::string s;
};

bool ascii_alnum(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

struct Matcher {
    const std::string & raw;
    std::string norm;   // 小写，v 记作 u（与读音的写法一致）
    const std::vector<Token> & toks;
    const std::function<std::optional<std::vector<std::string>>(const std::string &)> & readings;
    std::set<std::pair<size_t, size_t>> failed;
    std::vector<std::string> out;

    size_t skip_sep(size_t p) const {
        while (p < raw.size() && (raw[p] == '\'' || raw[p] == ' ')) p++;
        return p;
    }

    bool run(size_t t, size_t p) {
        p = skip_sep(p);
        if (t == toks.size()) return p == raw.size();
        if (failed.count({t, p})) return false;
        const Token & tk = toks[t];
        if (!tk.han) {
            const std::string & w = tk.s;
            bool ok = p + w.size() <= raw.size();
            for (size_t i = 0; ok && i < w.size(); i++) ok = lower(raw[p + i]) == lower(w[i]);
            if (ok) {
                out.push_back(raw.substr(p, w.size()));
                if (run(t + 1, p + w.size())) return true;
                out.pop_back();
            }
        } else if (auto rd = readings(tk.s)) {
            // 先试全拼（长的读音优先），再试简拼
            std::vector<size_t> lens;
            for (const auto & r : *rd) {
                if (!r.empty() && norm.compare(p, r.size(), r) == 0) lens.push_back(r.size());
            }
            std::sort(lens.begin(), lens.end(), [](size_t a, size_t b) { return a > b; });
            for (const auto & r : *rd) {
                if (r.size() >= 2 && (r[0] == 'z' || r[0] == 'c' || r[0] == 's') && r[1] == 'h' &&
                    norm.compare(p, 2, r, 0, 2) == 0) {
                    lens.push_back(2);
                } else if (!r.empty() && p < norm.size() && norm[p] == r[0]) {
                    lens.push_back(1);
                }
            }
            std::set<size_t> tried;
            for (size_t n : lens) {
                if (!tried.insert(n).second) continue;
                out.push_back(raw.substr(p, n));
                if (run(t + 1, p + n)) return true;
                out.pop_back();
            }
        }
        failed.insert({t, p});
        return false;
    }
};

}  // namespace

std::optional<std::string> mixed_preedit(
    const std::string & input, const std::string & text,
    const std::function<std::optional<std::vector<std::string>>(const std::string &)> & readings) {
    std::vector<Token> clean;
    bool brk = true;   // 英文词在空格和汉字处结束
    for (const std::string & ch : utf8_chars(text)) {
        const unsigned char c0 = static_cast<unsigned char>(ch[0]);
        if (ch.size() == 1 && ascii_alnum(c0)) {
            if (brk) clean.push_back({false, ""});
            clean.back().s += ch;
            brk = false;
        } else if (ch == " ") {
            brk = true;
        } else if (han_count(ch) == 1) {
            clean.push_back({true, ch});
            brk = true;
        } else {
            return std::nullopt;   // 其他字符（标点、符号）对不上输入
        }
    }
    if (clean.empty()) return std::nullopt;
    Matcher m{input, "", clean, readings, {}, {}};
    for (char c : input) m.norm += (lower(c) == 'v') ? 'u' : lower(c);
    if (!m.run(0, 0)) return std::nullopt;
    std::string s;
    for (size_t i = 0; i < m.out.size(); i++) s += (i ? " " : "") + m.out[i];
    return s;
}

}  // namespace suzu::logic
