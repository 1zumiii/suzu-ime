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
    return s;
}

}  // namespace suzu::input
