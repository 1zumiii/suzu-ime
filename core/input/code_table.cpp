#include "input/code_table.h"

#include <algorithm>
#include <unordered_set>

namespace suzu::input {

std::vector<CodeTable::Hit> CodeTable::lookup(const std::string & code) const {
    constexpr size_t kMore = 50;                 // 没打完的最多列几个
    std::vector<Hit> out;
    if (code.empty() || code[0] == rules_.pinyin_key) return out;
    const TextTable & t = *words_;
    std::unordered_set<std::string_view> seen;
    const auto all = t.prefix(code), exact = t.exact(all, code.size());
    for (uint32_t i = exact.begin; i < exact.end; i++) if (seen.insert(t.value(i)).second) out.push_back({std::string(t.value(i)), {}});
    if (!rules_.completion) return out;
    std::vector<uint32_t> more;
    for (uint32_t i = std::max(all.begin, exact.end); i < all.end; i++) more.push_back(i);
    const auto before = [&](uint32_t a, uint32_t b) {
        const size_t x = t.key(a).size(), y = t.key(b).size();
        return x != y ? x < y : t.weight(a) != t.weight(b) ? t.weight(a) > t.weight(b) : a < b;
    };
    const size_t n = std::min(more.size(), kMore);
    std::partial_sort(more.begin(), more.begin() + static_cast<std::ptrdiff_t>(n), more.end(), before);
    for (size_t k = 0; k < n; k++)
        if (seen.insert(t.value(more[k])).second) out.push_back({std::string(t.value(more[k])), std::string(t.key(more[k]).substr(code.size()))});
    return out;
}

std::string CodeTable::hint(std::string_view text) const {
    if (!codes_) return {};
    const auto r = codes_->equal(text);
    if (r.empty()) return {};
    std::string s(codes_->value(r.begin));
    if (r.end - r.begin > 1) s.append(" ").append(codes_->value(r.end - 1));
    if (const auto p = parts_ ? parts_->equal(text) : TextTable::Range(); !p.empty()) s.append("  ").append(parts_->value(p.begin));
    return s;
}

bool CodeTable::has(const std::string & code, std::string_view text) const {
    const auto r = words_->equal(code);
    for (uint32_t i = r.begin; i < r.end; i++) if (words_->value(i) == text) return true;
    return false;
}

std::string CodeTable::encode(std::string_view text) const {
    if (!codes_ || encoder_.rules.empty()) return {};
    std::vector<std::string> codes;
    for (size_t p = 0; p < text.size();) {
        size_t e = p + 1;
        while (e < text.size() && (static_cast<unsigned char>(text[e]) & 0xC0) == 0x80) e++;
        std::string best;                        // 全码：最长的，一样长的取靠前的
        const auto r = codes_->equal(text.substr(p, e - p));
        for (uint32_t i = r.begin; i < r.end; i++) {
            const std::string c(codes_->value(i));
            if (c.size() > best.size() && std::none_of(encoder_.exclude.begin(), encoder_.exclude.end(), [&](const std::regex & x) { return std::regex_match(c, x); })) best = c;
        }
        if (best.empty()) return {};
        codes.push_back(std::move(best));
        p = e;
    }
    return encoder_.encode(codes);
}

std::optional<CodeEncoder::Rule> CodeEncoder::parse(const std::string & formula, size_t least, size_t most) {
    Rule r;
    r.least = least;
    r.most = most;
    if (formula.empty() || formula.size() % 2 || !least || most < least) return std::nullopt;
    const auto index = [](char c, char a) { return c >= a + 20 ? c - (a + 26) : c - a; };   // U 到 Z 从末尾数
    for (size_t i = 0; i < formula.size(); i += 2) {
        const char w = formula[i], c = formula[i + 1];
        if (w < 'A' || w > 'Z' || c < 'a' || c > 'z') return std::nullopt;
        r.take.push_back({index(w, 'A'), index(c, 'a')});
    }
    return r;
}

std::string CodeEncoder::encode(const std::vector<std::string> & codes) const {
    const int n = static_cast<int>(codes.size());
    for (const Rule & r : rules) {
        if (codes.size() < r.least || codes.size() > r.most) continue;
        std::string out;
        int word = -1, at = -1;                  // 上一码取自哪里。已经取过的不再取，不够取的跳过
        for (auto [w, c] : r.take) {
            if (w < 0) w += n;
            if (w < 0 || w >= n || w < word) continue;
            const int size = static_cast<int>(codes[static_cast<size_t>(w)].size());
            if (c < 0) c += size;
            if (c < 0 || c >= size || (w == word && c <= at)) continue;
            out += codes[static_cast<size_t>(w)][static_cast<size_t>(c)];
            word = w;
            at = c;
        }
        if (!out.empty()) return out;
    }
    return {};
}

}  // namespace suzu::input
