// 键盘误触纠错词图（见 lexicon_typo.h）。
#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "lexicon/lexicon.h"
#include "lexicon/lexicon_typo.h"

namespace suzu {

namespace {

const char * kRows[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
const float kOffset[3] = {0.0f, 0.25f, 0.75f};

bool is_letter(char c) { return c >= 'a' && c <= 'z'; }
bool no_initial(char c) { return c == 'i' || c == 'u' || c == 'v'; }
bool two_letter_initial(const std::string & s, size_t pos) {
    return pos + 1 < s.size() && s[pos + 1] == 'h' && (s[pos] == 'z' || s[pos] == 'c' || s[pos] == 's');
}

}  // namespace

const char * typo_mode_name(TypoMode m) {
    switch (m) {
        case TypoMode::None: return "无扩展";
        case TypoMode::Old: return "旧规则";
        case TypoMode::CostLe2: return "代价≤2";
        case TypoMode::NoTail: return "去掉末位打成声母";
        case TypoMode::CostLe3: return "代价≤3";
        case TypoMode::Cost: return "带代价扩展";
    }
    return "?";
}

Keyboard::Keyboard() {
    std::array<int, 26> row{};
    std::array<float, 26> x{};
    for (int r = 0; r < 3; r++)
        for (int i = 0; kRows[r][i]; i++) {
            row[kRows[r][i] - 'a'] = r;
            x[kRows[r][i] - 'a'] = (float)i + kOffset[r];
        }
    for (int a = 0; a < 26; a++)
        for (int b = 0; b < 26; b++) {
            if (a == b) continue;
            const float dx = std::fabs(x[a] - x[b]);
            const int dr = std::abs(row[a] - row[b]);
            if ((dr == 0 && std::fabs(dx - 1.0f) < 1e-6f) || (dr == 1 && dx <= 0.6f + 1e-6f))
                nb_[a].push_back((char)('a' + b));
        }
}

const std::string & Keyboard::neighbors(char c) const {
    static const std::string empty;
    return is_letter(c) ? nb_[c - 'a'] : empty;
}

bool Keyboard::adjacent(char a, char b) const {
    return is_letter(a) && neighbors(a).find(b) != std::string::npos;
}

TypoLattice Lexicon::build_lattice_typo(const std::string & input, int max_homophones, int max_abbrev,
                                            const Keyboard & kb, const TypoOptions & opt) const {
    TypoLattice out;
    out.lat = build_lattice(input, max_homophones, max_abbrev);   // 与正式实现逐字相同的精确词图
    out.exact_empty = out.lat.empty();
    auto fill_exact_src = [&]() {
        out.src.assign(out.lat.size(), {});
        for (size_t u = 0; u < out.lat.size(); u++)
            for (const auto & sp : out.lat[u]) out.src[u].push_back(std::vector<WordSource>(sp.words.size()));
    };
    if (opt.mode == TypoMode::None || input.empty() || lat_groups_.empty() || max_homophones <= 0) {
        fill_exact_src();
        return out;
    }
    const size_t keep = std::min<size_t>((size_t)max_homophones, kLatticeKeepMax);

    // ---- 与 build_lattice 相同的输入清理、精确音节边、声母边（只用来判断可达，不改精确词图） ----
    std::string clean;
    std::vector<char> forced_break(input.size() + 1, 0);
    for (char c : input) {
        if (is_letter(c)) clean.push_back(c);
        else if (c == '\'') { if (!clean.empty()) forced_break[clean.size()] = 1; }
        else { fill_exact_src(); return out; }
    }
    const size_t N = clean.size();
    if (N == 0) { fill_exact_src(); return out; }
    auto crosses_break = [&](size_t u, size_t v) {
        for (size_t k = u + 1; k < v; k++) if (forced_break[k]) return true;
        return false;
    };
    auto is_syl_prefix = [&](const std::string & sub) {
        for (const auto & s : syllables_)
            if (s.size() >= sub.size() && s.compare(0, sub.size(), sub) == 0) return true;
        return false;
    };
    struct Edge { size_t end; uint16_t id; };
    std::vector<std::vector<Edge>> full(N);
    for (size_t u = 0; u < N; u++)
        for (size_t len = 1; len <= std::min(max_syllable_len_, N - u); len++) {
            if (crosses_break(u, u + len)) break;
            auto it = syllable_id_.find(clean.substr(u, len));
            if (it != syllable_id_.end()) full[u].push_back({u + len, it->second});
        }
    // 声母边：与 build_lattice 相同，只在纯全拼到不了终点时启用（只用精确边判断，精确保护不变）
    std::vector<std::vector<std::pair<size_t, std::string>>> init(N);
    bool use_init = false;
    {
        std::vector<char> f(N + 1, 0);
        f[0] = 1;
        for (size_t u = 0; u < N; u++)
            if (f[u]) for (const auto & e : full[u]) f[e.end] = 1;
        use_init = !f[N];
    }
    if (use_init) {
        for (size_t u = 0; u < N; u++) {
            if (two_letter_initial(clean, u) && !crosses_break(u, u + 2) && lat_initial_.count(clean.substr(u, 2)))
                init[u].push_back({u + 2, clean.substr(u, 2)});
            const char c = clean[u];
            if (initial_ok_[(size_t)(c - 'a')] && lat_initial_.count(std::string(1, c)))
                init[u].push_back({u + 1, std::string(1, c)});
            if (N - u >= 2 && N - u <= max_syllable_len_ && !crosses_break(u, N)) {
                std::string tail = clean.substr(u, N - u);
                if (!syllable_id_.count(tail) && is_syl_prefix(tail)) {
                    bool dup = false;
                    for (const auto & ie : init[u]) if (ie.first == N) dup = true;
                    if (!dup) init[u].push_back({N, tail});
                }
            }
        }
    }

    // ---- 纠错音节边：[u, u+len) 换一个字母后是音节。代价和启用条件按这条边自己的音节算 ----
    std::vector<std::vector<int32_t>> typo_from(N);
    for (size_t u = 0; u < N; u++)
        for (size_t len = 1; len <= std::min(max_syllable_len_, N - u); len++) {
            if (crosses_break(u, u + len)) break;
            const std::string s = clean.substr(u, len);
            const bool s_prefix = is_syl_prefix(s);
            for (size_t k = 0; k < len; k++)
                for (char c : kb.neighbors(s[k])) {
                    std::string t = s;
                    t[k] = c;
                    auto it = syllable_id_.find(t);
                    if (it == syllable_id_.end()) continue;
                    TypoSyl e;
                    e.begin = (uint32_t)u;
                    e.end = (uint32_t)(u + len);
                    e.syl = it->second;
                    e.pos = (uint32_t)(u + k);
                    e.typed = s[k];
                    e.truth = c;
                    e.first = k == 0;
                    e.tail_initial = k + 1 == len && !no_initial(s[k]);
                    e.old_ok = len >= 4 && k >= 1 && (k + 1 < len || no_initial(s[k])) && !s_prefix;
                    e.cost = opt.cost.base + (e.first ? opt.cost.first_letter : 0.f) +
                             (e.tail_initial ? opt.cost.tail_initial : 0.f);
                    bool on = true;
                    switch (opt.mode) {
                        case TypoMode::Old: on = e.old_ok; e.cost = 0; break;
                        case TypoMode::CostLe2: on = e.cost <= 2.0f + 1e-6f; break;
                        case TypoMode::NoTail: on = !e.tail_initial; break;
                        case TypoMode::CostLe3: on = e.cost <= 3.0f + 1e-6f; break;
                        default: break;
                    }
                    if (!on) continue;
                    typo_from[u].push_back((int32_t)out.syls.size());
                    out.syls.push_back(e);
                }
        }
    out.stats.typo_syls = out.syls.size();
    if (out.syls.empty()) { fill_exact_src(); return out; }

    // ---- 带编辑次数的可达：f[e][u] 从 0 用恰好 e 次纠错到 u；b[e][v] 从 v 用恰好 e 次纠错到终点 ----
    std::vector<char> f[2], b[2];
    for (int e = 0; e < 2; e++) { f[e].assign(N + 1, 0); b[e].assign(N + 1, 0); }
    f[0][0] = 1;
    for (size_t u = 0; u < N; u++)
        for (int e = 0; e < 2; e++) {
            if (!f[e][u]) continue;
            for (const auto & x : full[u]) f[e][x.end] = 1;
            for (const auto & x : init[u]) f[e][x.first] = 1;
            if (e == 0) for (int32_t t : typo_from[u]) f[1][out.syls[t].end] = 1;
        }
    b[0][N] = 1;
    for (size_t u = N; u-- > 0;)
        for (int e = 0; e < 2; e++) {
            bool r = false;
            for (const auto & x : full[u]) r = r || b[e][x.end];
            for (const auto & x : init[u]) r = r || b[e][x.first];
            if (e == 1) for (int32_t t : typo_from[u]) r = r || b[0][out.syls[t].end];
            b[e][u] = r;
        }
    auto ctx_ok = [&](size_t u, size_t v) { return (f[1][u] && b[0][v]) || (f[0][u] && b[1][v]); };

    // ---- 纠错一轮：每个起点 DFS，一个词至多消费一条纠错音节边 ----
    if (out.lat.empty()) out.lat.assign(N + 1, {});
    fill_exact_src();
    struct Cand { LatticeWord w; WordSource s; };
    for (size_t u = 0; u < N; u++) {
        if (!((f[0][u] || f[1][u]) && (b[0][u] || b[1][u]))) continue;
        std::map<size_t, std::vector<Cand>> cands;
        uint16_t key[kLatticeMaxChars];
        size_t key_n = 0;
        int visits = 0;
        bool hit = false;
        auto emit = [&](size_t v, int32_t typo) {
            const bool ok = typo >= 0 ? (f[0][u] && b[0][v]) : ctx_ok(u, v);
            if (!ok) return;
            const LatGroup * g = find_group(key, key_n);
            if (!g) return;
            for (uint32_t k = 0; k < g->count; k++) {
                Cand c{make_word(lat_words_[g->begin + k]), {}};
                if (typo >= 0) {
                    c.s.kind = WordSource::Typo;
                    c.s.typo = typo;
                    c.s.cost = out.syls[typo].cost;
                } else {
                    c.s.kind = WordSource::Context;
                }
                cands[v].push_back(std::move(c));
            }
        };
        auto dfs = [&](auto && self, size_t cur, int depth, int32_t typo) -> void {
            if (cur >= N || depth >= kLatticeMaxChars) return;
            for (const auto & x : full[cur]) {
                if (!(typo >= 0 ? b[0][x.end] : (b[0][x.end] || b[1][x.end]))) continue;
                if (++visits > opt.typo_visits) { hit = true; return; }
                key[key_n++] = x.id;
                emit(x.end, typo);
                self(self, x.end, depth + 1, typo);
                key_n--;
            }
            if (typo >= 0) return;   // 一个词至多一处纠错
            for (int32_t t : typo_from[cur]) {
                const TypoSyl & e = out.syls[t];
                if (!b[0][e.end]) continue;
                if (++visits > opt.typo_visits) { hit = true; return; }
                key[key_n++] = e.syl;
                emit(e.end, t);
                self(self, e.end, depth + 1, t);
                key_n--;
            }
        };
        dfs(dfs, u, 0, -1);
        if (hit) out.stats.visit_cap_hits++;
        // 声母单字边：纠错路径上新出现的位置也要能走下去（与 build_lattice 的兜底单字边相同，记为 Context）
        if (use_init) {
            for (const auto & ie : init[u]) {
                if (!ctx_ok(u, ie.first) || cands.count(ie.first)) continue;
                auto it = lat_initial_.find(ie.second);
                if (it == lat_initial_.end()) continue;
                for (uint32_t k = 0; k < std::min<uint32_t>((uint32_t)keep, it->second.count); k++)
                    cands[ie.first].push_back({make_word(lat_words_[it->second.begin + k]), {WordSource::Context, -2, 0}});
            }
        }

        // ---- 词边生成之后去重：同文同跨度精确优先，其次 Context，再次代价小的纠错来源 ----
        auto & spans = out.lat[u];
        for (auto & kv : cands) {
            const size_t v = kv.first;
            size_t si = 0;
            while (si < spans.size() && spans[si].end < v) si++;
            std::unordered_set<std::string> exact_text;
            if (si < spans.size() && spans[si].end == v)
                for (const auto & w : spans[si].words) exact_text.insert(w.text);
            std::unordered_map<std::string, size_t> best;
            std::vector<Cand> keep_c;
            for (auto & c : kv.second) {
                if (exact_text.count(c.w.text)) { out.stats.exact_shadowed++; continue; }
                auto it = best.find(c.w.text);
                if (it == best.end()) { best.emplace(c.w.text, keep_c.size()); keep_c.push_back(std::move(c)); continue; }
                Cand & o = keep_c[it->second];
                auto better = [](const Cand & a, const Cand & b) {
                    if (a.s.kind != b.s.kind) return a.s.kind == WordSource::Context;
                    if (a.s.cost != b.s.cost) return a.s.cost < b.s.cost;
                    return a.w.weight > b.w.weight;
                };
                if (o.s.kind == WordSource::Typo || c.s.kind == WordSource::Typo) out.stats.typo_merged++;
                if (better(c, o)) o = std::move(c);
            }
            std::vector<Cand> ctx, typ;
            for (auto & c : keep_c) (c.s.kind == WordSource::Context ? ctx : typ).push_back(std::move(c));
            std::stable_sort(ctx.begin(), ctx.end(), [](const Cand & a, const Cand & b) { return a.w.weight > b.w.weight; });
            std::stable_sort(typ.begin(), typ.end(), [&](const Cand & a, const Cand & b) {
                if (!opt.typo_by_weight && a.s.cost != b.s.cost) return a.s.cost < b.s.cost;
                return a.w.weight > b.w.weight;
            });
            if (opt.keep_context && ctx.size() > opt.keep_context) {
                out.stats.capped_context += ctx.size() - opt.keep_context;
                ctx.resize(opt.keep_context);
            }
            if (opt.keep_typo && typ.size() > opt.keep_typo) {
                out.stats.capped_typo += typ.size() - opt.keep_typo;
                typ.resize(opt.keep_typo);
            }
            if (ctx.empty() && typ.empty()) continue;
            if (!(si < spans.size() && spans[si].end == v)) {
                spans.insert(spans.begin() + (long)si, LatticeSpan{v, {}});
                out.src[u].insert(out.src[u].begin() + (long)si, std::vector<WordSource>());
            }
            for (auto * vec : {&ctx, &typ})
                for (auto & c : *vec) {
                    if (c.s.kind == WordSource::Typo) out.stats.typo_words++;
                    else out.stats.context_words++;
                    spans[si].words.push_back(std::move(c.w));
                    out.src[u][si].push_back(c.s);
                }
        }
    }
    // 纠错代价写进 prior，只写一次（解码器沿边累加 prior，打分器和重排层不得再扣）
    if (opt.apply_prior)
        for (size_t u = 0; u < out.lat.size(); u++)
            for (size_t j = 0; j < out.lat[u].size(); j++)
                for (size_t i = 0; i < out.lat[u][j].words.size(); i++)
                    if (out.src[u][j][i].kind == WordSource::Typo) out.lat[u][j].words[i].prior -= opt.prior_scale * out.src[u][j][i].cost;
    // 词图本身须能从 0 走到 N
    std::vector<char> lf(N + 1, 0);
    lf[0] = 1;
    for (size_t u = 0; u < N; u++)
        if (lf[u]) for (const auto & sp : out.lat[u]) lf[sp.end] = 1;
    if (!lf[N]) { out.lat.clear(); out.src.clear(); }
    return out;
}

}  // namespace suzu
