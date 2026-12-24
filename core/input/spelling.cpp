#include "input/spelling.h"

#include <algorithm>

#include "logic/shuangpin_schemes.h"
#include "logic/spelling_rules.h"

namespace suzu::input {

void RuleSpelling::add(Readings & v, Match m, float cost, uint32_t pairs, uint16_t syllable) {
    auto it = std::find_if(v.begin(), v.end(), [&](const Reading & r) { return r.match == m && r.cost == cost && r.pairs == pairs; });
    if (it == v.end()) it = v.insert(v.end(), {m, cost, pairs, {}});
    if (std::find(it->syllables.begin(), it->syllables.end(), syllable) == it->syllables.end()) it->syllables.push_back(syllable);
}

RuleSpelling::RuleSpelling(const std::vector<std::string> & syllables, const std::vector<std::string> & rules, Options opt)
    : keys_(std::move(opt.keys)), costs_(opt.costs), slips_(opt.typo_rules && opt.slips), keypad_(opt.keypad) {
    for (const auto & [text, sources] : logic::spelling::compile(rules, syllables, opt.typo_rules, &skipped_)) {
        max_len_ = std::max(max_len_, text.size());
        for (const auto & s : sources) {
            int unknown = s.fuzzy;
            for (size_t i = 0; i < logic::spelling::kPairs; i++) unknown -= s.pairs >> i & 1;
            pairs_ |= s.pairs;
            const float cost = costs_.fuzzy * unknown + costs_.typo * s.typo + costs_.abbrev * s.abbrev;
            const Match m = s.abbrev ? Match::Abbrev : s.typo ? Match::Typo : s.fuzzy ? Match::Fuzzy : Match::Exact;
            add((s.abbrev ? abbrev_ : full_)[text], m, cost, s.pairs, s.syllable);
            if (s.exact())
                for (size_t n = 1; n < text.size(); n++) add(prefix_[text.substr(0, n)], Match::Completion, costs_.completion, 0, s.syllable);
        }
    }
}

std::vector<std::vector<std::string>> RuleSpelling::spellings() const {
    std::vector<std::vector<std::string>> v;
    for (const auto & [text, readings] : full_) {
        // 九键的数字打法只用来拼音节；文字表仍按字母，否则一个词会有一堆字母与数字混着的键
        if (std::any_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) continue;
        for (const auto & r : readings)
            for (uint16_t s : r.syllables) {
                if (r.match != Match::Exact) continue;
                if (v.size() <= s) v.resize(s + 1u);
                v[s].push_back(text);
            }
    }
    for (auto & x : v) std::sort(x.begin(), x.end());
    return v;
}

FullPinyin::FullPinyin(const std::vector<std::string> & syllables)
    : RuleSpelling(syllables, {"derive/^([nl])ve$/$1ue/", "derive/^([nl])ue$/$1ve/", "derive/^([jqxy])u/$1v/", "derive/^([jqxy])v/$1u/"}, {}) {}

std::shared_ptr<const RuleSpelling> shuangpin(const std::vector<std::string> & syllables, const logic::shuangpin::SchemeDef & d,
                                              const std::vector<std::string> & extra) {
    std::vector<std::string> rules = extra;
    rules.insert(rules.end(), d.algebra, d.algebra + d.algebra_n);
    RuleSpelling::Options opt;
    if (std::string_view(d.alphabet).find(';') != std::string_view::npos) opt.keys += ';';
    return std::make_shared<RuleSpelling>(syllables, rules, opt);
}

std::vector<std::vector<SyllableEdge>> RuleSpelling::whole(const std::string & raw) const {
    std::vector<std::vector<SyllableEdge>> out(raw.size() + 1);
    for (size_t p = 0; p < raw.size(); p++)
        for (size_t e = p + 1; e <= raw.size() && e - p <= max_len_ && raw[e - 1] != '\''; e++) {
            const auto it = full_.find(raw.substr(p, e - p));
            if (it == full_.end()) continue;
            size_t end = e;
            while (end < raw.size() && raw[end] == '\'') end++;
            for (const auto & r : it->second) if (r.match <= Match::Fuzzy) out[p].push_back({static_cast<uint32_t>(end), r.syllables, r.match, 0.f, r.pairs});
        }
    return out;
}

SyllableGraph RuleSpelling::parse(const std::string & raw, uint32_t from, const PairCosts & pairs, std::vector<Latin> latin) const {
    const uint32_t n = static_cast<uint32_t>(raw.size());
    auto skip = [&](uint32_t p) { while (p < n && raw[p] == '\'') p++; return p; };
    SyllableGraph g;
    g.out.resize(n + 1);
    g.start = g.reach = skip(std::min(from, n));
    float beside = 0.f;
    auto put = [&](uint32_t p, uint32_t end, const Readings & readings) {
        for (const auto & r : readings) {
            float cost = r.cost + (r.match == Match::Abbrev ? beside : 0.f);
            for (size_t i = 0; r.pairs >> i; i++) if (r.pairs >> i & 1) cost += pairs[i];
            g.out[p].push_back({end, r.syllables, r.match, cost, r.pairs});
        }
    };
    // 整段就是一个英文词的由文字表给出，不算连写
    latin.erase(std::remove_if(latin.begin(), latin.end(), [&](Latin & s) {
        s.end = skip(s.end);
        return s.begin < g.start || (s.begin == g.start && s.end == n);
    }), latin.end());
    // 能走到末尾的边留下，其余去掉
    const auto prune = [&] {
        std::vector<char> live(n + 1, 0);
        live[g.reach] = 1;
        for (uint32_t p = g.reach; p-- > g.start;) {
            auto & v = g.out[p];
            v.erase(std::remove_if(v.begin(), v.end(), [&](const SyllableEdge & e) { return !live[e.end]; }), v.end());
            live[p] = !v.empty();
        }
        for (uint32_t p = g.reach + 1; p <= n; p++) g.out[p].clear();
        latin.erase(std::remove_if(latin.begin(), latin.end(), [&](const Latin & s) {
            return s.end > g.reach || std::none_of(g.out[s.begin].begin(), g.out[s.begin].end(), [&](const SyllableEdge & e) { return e.syllables.empty() && e.end == s.end; });
        }), latin.end());
    };
    // 怎么走到这里的：全是拼音；经过了带大写的英文；经过了全小写的英文
    enum : uint8_t { kPinyin = 1, kSure = 2, kMaybe = 4 };
    // 先不用简拼；不能整段拼完再重来，这时每个位置都可以只打声母
    bool spelled = false;
    for (bool initials = false;; initials = true) {
        for (auto & v : g.out) v.clear();
        std::vector<uint8_t> seen(n + 1, 0);
        seen[g.start] = kPinyin;
        g.reach = g.start;
        std::string piece;
        std::vector<std::pair<uint32_t, bool>> tails;   // 从这里到末尾可能是一个没打完的音节；末尾本身是否就是音节
        for (uint32_t p = g.start; p < n; p++) {
            if (!seen[p]) continue;
            piece.clear();
            bool exact_tail = false;
            for (uint32_t e = p + 1; e <= n && e - p <= max_len_ && raw[e - 1] != '\''; e++) {
                piece += raw[e - 1];
                const auto full = full_.find(piece);
                const auto part = initials ? abbrev_.find(piece) : abbrev_.end();
                if (full == full_.end() && part == abbrev_.end()) continue;
                const uint32_t end = skip(e);
                if (full != full_.end()) {
                    put(p, end, full->second);
                    exact_tail = exact_tail || (e == n && std::any_of(full->second.begin(), full->second.end(), [](const Reading & r) { return r.match == Match::Exact; }));
                }
                if (part != abbrev_.end()) put(p, end, part->second);
                seen[end] |= seen[p];
                g.reach = std::max(g.reach, end);
            }
            for (const auto & s : latin) {
                if (s.begin != p) continue;
                if (std::none_of(g.out[p].begin(), g.out[p].end(), [&](const SyllableEdge & e) { return e.syllables.empty() && e.end == s.end; }))
                    g.out[p].push_back({s.end, {}, Match::Exact, 0.f, 0});
                seen[s.end] |= !s.sure || seen[p] == kMaybe ? kMaybe : kSure;
                g.reach = std::max(g.reach, s.end);
            }
            if (n - p <= max_len_ && raw.find('\'', p) == std::string::npos) tails.push_back({p, exact_tail});
        }
        if (!initials) {
            spelled = seen[n] & (kPinyin | kSure);
            if (seen[n] & kPinyin) for (auto & s : latin) if (!s.sure) s.score += costs_.latin;
        }
        const bool brief = keypad_ && n - g.start <= keypad_;
        bool ended = false;                      // 九键：前面拼得通，末尾是一个没打完的音节
        for (const auto & [p, whole] : tails) {
            const auto it = prefix_.find(raw.substr(p));
            if (it == prefix_.end()) continue;
            Readings v = it->second;
            if (whole || spelled) for (auto & r : v) r.cost += whole ? costs_.early : costs_.guess;
            put(p, n, v);
            g.reach = n;
            ended = keypad_ != 0;
        }
        if (initials || ((spelled || ended) && !brief)) break;
        // 全小写的英文，前后要不靠简拼就能一直接到末尾，否则不认
        const auto sure = std::stable_partition(latin.begin(), latin.end(), [](const Latin & s) { return !s.sure && !s.text.empty(); });
        const bool maybe = sure != latin.begin();
        std::vector<Latin> rest(sure, latin.end());
        latin.erase(sure, latin.end());
        if (g.reach == n) prune(); else latin.clear();
        if (!latin.empty()) beside = costs_.beside;
        const bool dropped = maybe && latin.empty();
        latin.insert(latin.end(), rest.begin(), rest.end());
        if (abbrev_.empty() && !dropped) break;  // 没有简拼的方案只在去掉它们之后再切一遍
    }
    if (slips_ && latin.empty() && repair(raw, g)) {
        g.reach = n;
        // 原先走不到的位置还没有切过（inhao 的 hao）
        std::vector<char> seen(n + 1, 0);
        seen[g.start] = 1;
        for (uint32_t p = g.start; p < n; p++) {
            if (!seen[p]) continue;
            const bool fresh = g.out[p].empty();
            for (uint32_t e = p + 1; fresh && e <= n && e - p <= max_len_; e++) {
                const auto full = full_.find(raw.substr(p, e - p));
                if (full != full_.end()) put(p, e, full->second);
            }
            for (const auto & e : g.out[p]) seen[e.end] = 1;
        }
    }
    prune();
    // a→m、m→b 都成立，而 a→b 本身就是一个音节：m 是勉强的断点
    for (uint32_t a = g.start; a < g.reach; a++)
        for (const auto & whole : g.out[a])
            for (const auto & left : g.out[a])
                if (whole.match == Match::Exact && left.match == Match::Exact && left.end < whole.end && raw[left.end - 1] != '\'')
                    for (auto & right : g.out[left.end])
                        if (right.end == whole.end && right.match == Match::Exact) right.cost = std::min(right.cost, costs_.split);
    g.latin = std::move(latin);
    return g;
}

}  // namespace suzu::input
