#include "logic/spelling_rules.h"

#include <algorithm>
#include <optional>
#include <regex>

namespace suzu::logic::spelling {

namespace {

std::wstring widen(std::string_view s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { out += static_cast<wchar_t>(c); i += 1; }
        else if ((c >> 5) == 6 && i + 1 < s.size()) {
            out += static_cast<wchar_t>(((c & 0x1f) << 6) | (s[i + 1] & 0x3f));
            i += 2;
        } else if ((c >> 4) == 14 && i + 2 < s.size()) {
            out += static_cast<wchar_t>(((c & 0x0f) << 12) | ((s[i + 1] & 0x3f) << 6) | (s[i + 2] & 0x3f));
            i += 3;
        } else {
            out += L'?';   // 规则里只有 BMP 字符（带圈字母），其他不会出现
            i += 1;
        }
    }
    return out;
}

std::string narrow(const std::wstring & w) {
    std::string out;
    for (wchar_t wc : w) {
        const unsigned v = static_cast<unsigned>(wc);
        if (v < 0x80) out += static_cast<char>(v);
        else if (v < 0x800) { out += static_cast<char>(0xc0 | (v >> 6)); out += static_cast<char>(0x80 | (v & 0x3f)); }
        else {
            out += static_cast<char>(0xe0 | ((v >> 12) & 0x0f));
            out += static_cast<char>(0x80 | ((v >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (v & 0x3f));
        }
    }
    return out;
}

struct Rule {
    enum class Op { Xform, Derive, Fuzz, Abbrev, Erase, Xlit } op;
    std::optional<std::wstring> literal;   // 形如 ^bang$ 的规则只对一个拼写起作用，直接查表（误触规则有上千条）
    std::wregex re;
    std::wstring a, b;                     // 替换式；xlit 是两张字符表
};

// op 后的第一个字符是分隔符，如 xform/^zh/Ⓥ/
std::optional<Rule> parse(const std::string & text) {
    const std::wstring w = widen(text);
    size_t i = 0;
    while (i < w.size() && w[i] >= L'a' && w[i] <= L'z') i++;
    if (i == 0 || i >= w.size()) return std::nullopt;
    const std::wstring op = w.substr(0, i);
    const wchar_t sep = w[i];
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (size_t j = i + 1; j < w.size(); j++) {
        if (w[j] == sep) { parts.push_back(cur); cur.clear(); }
        else cur += w[j];
    }
    if (!cur.empty()) parts.push_back(cur);
    Rule r;
    if (op == L"xlit") {
        if (parts.size() < 2 || parts[0].size() != parts[1].size()) return std::nullopt;
        r.op = Rule::Op::Xlit;
        r.a = parts[0];
        r.b = parts[1];
        return r;
    }
    if (op == L"erase") r.op = Rule::Op::Erase;
    else if (op == L"xform") r.op = Rule::Op::Xform;
    else if (op == L"derive") r.op = Rule::Op::Derive;
    else if (op == L"fuzz") r.op = Rule::Op::Fuzz;
    else if (op == L"abbrev") r.op = Rule::Op::Abbrev;
    else return std::nullopt;
    if (parts.size() < (r.op == Rule::Op::Erase ? 1u : 2u)) return std::nullopt;
    if (parts.size() > 1) r.a = parts[1];
    const std::wstring & p = parts[0];
    if (p.size() > 2 && p.front() == L'^' && p.back() == L'$' && r.a.find(L'$') == std::wstring::npos &&
        std::all_of(p.begin() + 1, p.end() - 1, [](wchar_t c) { return c >= L'a' && c <= L'z'; })) {
        r.literal = p.substr(1, p.size() - 2);
        return r;
    }
    try {
        r.re = std::wregex(p, std::regex::ECMAScript | std::regex::optimize);
    } catch (const std::regex_error &) {
        return std::nullopt;
    }
    return r;
}

bool in(wchar_t c, const wchar_t * set) { return std::wstring_view(set).find(c) != std::wstring_view::npos; }

// 两种写法归一后相同，说明只差在 u/v 上
std::wstring plain(std::wstring s) {
    if (s.size() > 1 && in(s[0], L"nljqxy") && s[1] == L'v') s[1] = L'u';
    return s;
}

// 归一后相同，说明只差在常见的模糊音对上：z/zh、c/ch、s/sh、n/l、r/l、f/h、an/ang、en/eng、in/ing
std::wstring fold(std::wstring s) {
    s = plain(std::move(s));
    if (s.size() > 1 && in(s[0], L"zcs") && s[1] == L'h') s.erase(1, 1);
    else if (!s.empty() && in(s[0], L"nr")) s[0] = L'l';
    else if (!s.empty() && s[0] == L'f') s[0] = L'h';
    const size_t n = s.size();
    if (n > 2 && s[n - 1] == L'g' && s[n - 2] == L'n' && in(s[n - 3], L"aei")) s.pop_back();
    return s;
}

struct Delta { uint8_t fuzzy = 0, typo = 0, abbrev = 0; uint32_t pairs = 0; };

struct PairText { const char * from, * to; bool initial; };
constexpr PairText kPairText[kPairs] = {
    {"zh", "z", true}, {"ch", "c", true}, {"sh", "s", true}, {"z", "zh", true}, {"c", "ch", true}, {"s", "sh", true},
    {"ang", "an", false}, {"eng", "en", false}, {"ing", "in", false}, {"an", "ang", false}, {"en", "eng", false}, {"in", "ing", false},
    {"n", "l", true}, {"l", "n", true}, {"r", "l", true}, {"l", "r", true}, {"f", "h", true}, {"h", "f", true}};

bool applies(const PairText & p, std::string_view s) {
    const std::string_view f = p.from;
    if (s.size() < f.size()) return false;
    if (!p.initial) return s.substr(s.size() - f.size()) == f;
    return s.substr(0, f.size()) == f && !(f.size() == 1 && std::string_view("zcs").find(f[0]) != std::string_view::npos && s.size() > 1 && s[1] == 'h');
}

// 一条模糊音规则把 from 改成 to，是哪一对；认不出时为 0
uint32_t pair_of(const std::string & from, const std::string & to) {
    for (size_t i = 0; i < kPairs; i++) {
        const PairText & p = kPairText[i];
        if (!applies(p, from)) continue;
        const size_t n = std::string_view(p.from).size();
        if (to == (p.initial ? p.to + from.substr(n) : from.substr(0, from.size() - n) + p.to)) return 1u << i;
    }
    return 0;
}

using Work = std::map<std::wstring, std::vector<Source>>;

void add(Work & m, const std::wstring & sp, const std::vector<Source> & from, Delta d = {}) {
    auto & v = m[sp];
    auto cost = [](const Source & s) { return (s.abbrev << 16) | (s.typo << 8) | s.fuzzy; };
    for (Source s : from) {
        s.fuzzy = static_cast<uint8_t>(s.fuzzy + d.fuzzy);
        s.typo = static_cast<uint8_t>(s.typo + d.typo);
        s.abbrev = static_cast<uint8_t>(s.abbrev + d.abbrev);
        s.pairs |= d.pairs;
        auto it = std::lower_bound(v.begin(), v.end(), s.syllable, [](const Source & a, uint16_t id) { return a.syllable < id; });
        if (it == v.end() || it->syllable != s.syllable) v.insert(it, s);
        else if (cost(s) < cost(*it)) *it = s;
    }
}

}  // namespace

const char * name(Pair p) {
    static const char * const v[kPairs] = {"zh>z", "ch>c", "sh>s", "z>zh", "c>ch", "s>sh", "ang>an", "eng>en", "ing>in",
                                           "an>ang", "en>eng", "in>ing", "n>l", "l>n", "r>l", "l>r", "f>h", "h>f"};
    return v[static_cast<size_t>(p)];
}

bool shorter(Pair p) {
    const PairText & t = kPairText[static_cast<size_t>(p)];
    return std::string_view(t.to).size() < std::string_view(t.from).size();
}

uint32_t possible(const std::string & syllable) {
    uint32_t v = 0;
    for (size_t i = 0; i < kPairs; i++) if (applies(kPairText[i], syllable)) v |= 1u << i;
    return v;
}

Table compile(const std::vector<std::string> & rules, const std::vector<std::string> & syllables, bool typo_rules,
              std::vector<std::string> * skipped) {
    Work cur;
    for (size_t i = 0; i < syllables.size(); i++) add(cur, widen(syllables[i]), {Source{static_cast<uint16_t>(i)}});
    for (const auto & text : rules) {
        const auto rule = parse(text);
        if (!rule) { if (skipped) skipped->push_back(text); continue; }
        auto rewrite = [&](const std::wstring & sp) { return rule->literal ? rule->a : std::regex_replace(sp, rule->re, rule->a); };
        auto each = [&](auto && f) {
            if (!rule->literal) { for (const auto & [sp, from] : cur) f(sp, from); return; }
            if (auto it = cur.find(*rule->literal); it != cur.end()) f(it->first, it->second);
        };
        switch (rule->op) {
        case Rule::Op::Derive:
        case Rule::Op::Fuzz:
        case Rule::Op::Abbrev: {
            std::vector<std::pair<std::wstring, std::pair<std::vector<Source>, Delta>>> more;
            each([&](const std::wstring & sp, const std::vector<Source> & from) {
                std::wstring out = rewrite(sp);
                if (out.empty() || out == sp) return;
                Delta d;
                if (rule->op == Rule::Op::Abbrev) d.abbrev = 1;
                else if (rule->op == Rule::Op::Fuzz) d.fuzzy = 1;
                else if (plain(out) == plain(sp)) {}
                else if (fold(out) == fold(sp)) d.fuzzy = 1;
                else if (typo_rules) d.typo = 1;
                if (d.fuzzy) d.pairs = pair_of(narrow(sp), narrow(out));
                more.push_back({std::move(out), {from, d}});
            });
            for (const auto & [sp, x] : more) add(cur, sp, x.first, x.second);
            break;
        }
        case Rule::Op::Erase:
            if (rule->literal) { cur.erase(*rule->literal); break; }
            for (auto it = cur.begin(); it != cur.end();) it = std::regex_match(it->first, rule->re) ? cur.erase(it) : std::next(it);
            break;
        case Rule::Op::Xform:
        case Rule::Op::Xlit: {
            Work next;
            for (const auto & [sp, from] : cur) {
                std::wstring out = sp;
                if (rule->op == Rule::Op::Xlit) {
                    for (auto & ch : out) if (const size_t p = rule->a.find(ch); p != std::wstring::npos) ch = rule->b[p];
                } else if (!rule->literal || sp == *rule->literal) {
                    out = rewrite(sp);
                }
                add(next, out.empty() ? sp : out, from);
            }
            cur.swap(next);
            break;
        }
        }
    }
    Table t;
    for (auto & [sp, from] : cur) t.emplace(narrow(sp), std::move(from));
    return t;
}

}  // namespace suzu::logic::spelling
