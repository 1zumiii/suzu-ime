// 规则表之外的手误：编码怎么切都有一处拼不通时，假设恰好错了一键，把那个音节原本可能的样子补进拼写图。
// 其余部分必须都是完整的音节：正常输入、还没打完的输入不受影响，简拼里也不猜。
#include <algorithm>
#include <string_view>

#include "input/spelling.h"

namespace suzu::input {

namespace {
constexpr uint32_t kMinCode = 4;   // 再短的编码改一键就能变成太多东西
// 键盘上挨着的键，下标为字母
constexpr std::string_view kNear[26] = {"qwsz", "vghn", "xdfv", "serfcx", "wrsd", "drtgvc", "ftyhbv", "gyujnb", "uojk", "huikmn", "jiolm", "kop", "njk",
                                        "bhjm", "ipkl", "ol", "wa", "etdf", "awedxz", "ryfg", "yihj", "cfgb", "qeas", "zsdc", "tugh", "asx"};
}  // namespace

bool RuleSpelling::repair(const std::string & raw, SyllableGraph & g) const {
    const uint32_t n = static_cast<uint32_t>(raw.size());
    // 没有 v 开头的音节，这样的编码是符号与工具的前缀（vbai → 佰）
    if (n < g.start + kMinCode || raw[g.start] == 'v' || !std::all_of(raw.begin() + g.start, raw.end(), [](char c) { return c >= 'a' && c <= 'z'; })) return false;
    const auto reading = [&](const std::string & s, Match worst) -> const Reading * {
        const auto it = full_.find(s);
        if (it == full_.end()) return nullptr;
        for (const auto & r : it->second) if (r.match <= worst) return &r;
        return nullptr;
    };
    // 从开头到这里、从这里到末尾都拼得通
    std::vector<char> left(n + 1, 0), right(n + 1, 0);
    left[g.start] = right[n] = 1;
    for (uint32_t p = g.start; p < n; p++)
        for (uint32_t e = p + 1; left[p] && e <= n && e - p <= max_len_; e++) if (!left[e] && reading(raw.substr(p, e - p), Match::Fuzzy)) left[e] = 1;
    for (uint32_t p = n; p-- > g.start;) {
        for (uint32_t e = p + 1; !right[p] && e <= n && e - p <= max_len_; e++) right[p] = right[e] && reading(raw.substr(p, e - p), Match::Fuzzy);
    }
    if (left[n]) return false;
    for (uint32_t p = g.start; p < n; p++) if (left[p] && prefix_.count(raw.substr(p))) return false;   // 只是末尾没打完

    bool found = false;
    for (uint32_t p = g.start; p < n; p++) {
        for (uint32_t e = p + 2; left[p] && e <= n && e - p <= max_len_ * 2; e++) {
            if (!right[e]) continue;
            const std::string typed = raw.substr(p, e - p);
            std::vector<uint16_t> known;               // 已经能这样读的不重复给
            for (const auto & x : g.out[p])
                if (x.end == e && x.match != Match::Abbrev) known.insert(known.end(), x.syllables.begin(), x.syllables.end());
            const auto offer = [&](float cost, auto && variants) {
                SyllableEdge edge{e, {}, Match::Repair, cost, 0};
                variants([&](const std::string & s) {
                    const Reading * r = reading(s, Match::Exact);
                    if (!r) return;
                    for (uint16_t id : r->syllables) {
                        if (std::find(known.begin(), known.end(), id) != known.end()) continue;
                        known.push_back(id);
                        edge.syllables.push_back(id);
                    }
                });
                if (edge.syllables.empty()) return;
                g.out[p].push_back(std::move(edge));
                found = true;
            };
            std::string s = typed;
            if (typed.size() <= max_len_) {
                offer(costs_.swapped, [&](auto && look) {
                    for (size_t i = 0; i + 1 < s.size(); i++) { std::swap(s[i], s[i + 1]); look(s); std::swap(s[i], s[i + 1]); }
                });
                offer(costs_.nearby, [&](auto && look) {
                    for (size_t i = 0; i < s.size(); i++) { for (char x : kNear[typed[i] - 'a']) { s[i] = x; look(s); } s[i] = typed[i]; }
                });
                if (!abbrev_.count(typed)) offer(costs_.missing, [&](auto && look) {
                    for (size_t i = 0; i <= typed.size(); i++) for (char x = 'a'; x <= 'z'; x++) look(typed.substr(0, i) + x + typed.substr(i));
                });
            }
            if (typed.size() <= max_len_ + 1) offer(costs_.extra, [&](auto && look) {
                for (size_t i = 0; i < typed.size(); i++) look(typed.substr(0, i) + typed.substr(i + 1));
            });
            for (uint32_t m = p + 1; m < e; m++) {     // 打反的两键分属前后两个音节
                std::swap(s[m - p - 1], s[m - p]);
                const Reading * a = reading(s.substr(0, m - p), Match::Exact);
                const Reading * b = a ? reading(s.substr(m - p), Match::Exact) : nullptr;
                std::swap(s[m - p - 1], s[m - p]);
                if (!b) continue;
                g.out[p].push_back({e, a->syllables, Match::Repair, costs_.swapped, 0, b->syllables, m});
                found = true;
            }
        }
    }
    return found;
}

}  // namespace suzu::input
