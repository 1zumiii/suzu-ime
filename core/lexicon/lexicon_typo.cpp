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
                                        const Keyboard & kb, const TypoOptions & opt, const ModelBinding * b) const {
    TypoLattice out;
    out.lat = build_lattice(input, max_homophones, max_abbrev, b);   // 视图版精确词图（已与原实现逐项对照）
    out.exact_empty = out.lat.empty();
    auto fill_exact_src = [&]() {
        out.src.assign(out.lat.size(), {});
        for (size_t u = 0; u < out.lat.size(); u++)
            for (const auto & sp : out.lat[u]) out.src[u].push_back(std::vector<WordSource>(sp.words.size()));
    };
    // 原实现：lat_groups_.empty()。视图下“这个模型没有任何组”与原实现“加载出空组表”等价；
    // 视图不兼容（错代）时直接返回空，与其他查询接口一致
    if (!compatible(b)) return {};
    if (opt.mode == TypoMode::None || input.empty() || lat_groups_.empty() || (b && !b->has_entries_) ||
        max_homophones <= 0) {
        fill_exact_src();
        return out;
    }
    const size_t keep = std::min<size_t>((size_t)max_homophones, kLatticeKeepMax);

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
    // 原实现遍历 syllables_（加载时只登记可编码行的音节）；这里只看视图启用的音节
    auto is_syl_prefix = [&](const std::string & sub) {
        for (size_t sid = 0; sid < syllables_.size(); sid++) {
            const std::string & s = syllables_[sid];
            if (syl_on((uint16_t)sid, b) && s.size() >= sub.size() && s.compare(0, sub.size(), sub) == 0) return true;
        }
        return false;
    };
    const size_t max_len = max_syl(b);
    struct Edge { size_t end; uint16_t id; };
    std::vector<std::vector<Edge>> full(N);
    for (size_t u = 0; u < N; u++)
        for (size_t len = 1; len <= std::min(max_len, N - u); len++) {
            if (crosses_break(u, u + len)) break;
            const int id = syl_lookup(clean.substr(u, len), b);
            if (id >= 0) full[u].push_back({u + len, (uint16_t)id});
        }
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
            if (two_letter_initial(clean, u) && !crosses_break(u, u + 2) && has_initial(clean.substr(u, 2), b))
                init[u].push_back({u + 2, clean.substr(u, 2)});
            const char c = clean[u];
            if (init_on(c, b) && has_initial(std::string(1, c), b)) init[u].push_back({u + 1, std::string(1, c)});
            if (N - u >= 2 && N - u <= max_len && !crosses_break(u, N)) {
                std::string tail = clean.substr(u, N - u);
                if (syl_lookup(tail, b) < 0 && is_syl_prefix(tail)) {
                    bool dup = false;
                    for (const auto & ie : init[u]) if (ie.first == N) dup = true;
                    if (!dup) init[u].push_back({N, tail});
                }
            }
        }
    }

    // ---- 纠错音节边：目标音节须在视图里启用（原实现的音节表里根本没有只来自词表外字的音节）
    std::vector<std::vector<int32_t>> typo_from(N);
    for (size_t u = 0; u < N; u++)
        for (size_t len = 1; len <= std::min(max_len, N - u); len++) {
            if (crosses_break(u, u + len)) break;
            const std::string s = clean.substr(u, len);
            const bool s_prefix = is_syl_prefix(s);
            for (size_t k = 0; k < len; k++)
                for (char c : kb.neighbors(s[k])) {
                    std::string t = s;
                    t[k] = c;
                    const int sid = syl_lookup(t, b);
                    if (sid < 0) continue;
                    TypoSyl e;
                    e.begin = (uint32_t)u;
                    e.end = (uint32_t)(u + len);
                    e.syl = (uint16_t)sid;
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
            if (!opt.swap || s_prefix || opt.mode == TypoMode::Old) continue;
            for (size_t k = 0; k + 1 < len; k++) {
                if (s[k] == s[k + 1]) continue;
                std::string t = s;
                std::swap(t[k], t[k + 1]);
                const int sid = syl_lookup(t, b);
                if (sid < 0) continue;
                TypoSyl e;
                e.begin = (uint32_t)u;
                e.end = (uint32_t)(u + len);
                e.syl = (uint16_t)sid;
                e.pos = (uint32_t)(u + k);
                e.typed = s[k];
                e.truth = t[k];
                e.swap = true;
                e.first = k == 0;
                e.tail_initial = k + 2 == len && !no_initial(s[len - 1]);
                e.cost = opt.cost.base + (e.first ? opt.cost.first_letter : 0.f) +
                         (e.tail_initial ? opt.cost.tail_initial : 0.f);
                bool on = true;
                switch (opt.mode) {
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

    std::vector<char> f[2], bk[2];
    for (int e = 0; e < 2; e++) { f[e].assign(N + 1, 0); bk[e].assign(N + 1, 0); }
    f[0][0] = 1;
    for (size_t u = 0; u < N; u++)
        for (int e = 0; e < 2; e++) {
            if (!f[e][u]) continue;
            for (const auto & x : full[u]) f[e][x.end] = 1;
            for (const auto & x : init[u]) f[e][x.first] = 1;
            if (e == 0) for (int32_t t : typo_from[u]) f[1][out.syls[t].end] = 1;
        }
    bk[0][N] = 1;
    for (size_t u = N; u-- > 0;)
        for (int e = 0; e < 2; e++) {
            bool r = false;
            for (const auto & x : full[u]) r = r || bk[e][x.end];
            for (const auto & x : init[u]) r = r || bk[e][x.first];
            if (e == 1) for (int32_t t : typo_from[u]) r = r || bk[0][out.syls[t].end];
            bk[e][u] = r;
        }
    auto ctx_ok = [&](size_t u, size_t v) { return (f[1][u] && bk[0][v]) || (f[0][u] && bk[1][v]); };

    if (out.lat.empty()) out.lat.assign(N + 1, {});
    fill_exact_src();
    struct Cand { LatticeWord w; WordSource s; };
    for (size_t u = 0; u < N; u++) {
        if (!((f[0][u] || f[1][u]) && (bk[0][u] || bk[1][u]))) continue;
        std::map<size_t, std::vector<Cand>> cands;
        uint16_t key[kLatticeMaxChars];
        size_t key_n = 0;
        int visits = 0;
        bool hit = false;
        auto emit = [&](size_t v, int32_t typo) {
            const bool ok = typo >= 0 ? (f[0][u] && bk[0][v]) : ctx_ok(u, v);
            if (!ok) return;
            const LatGroup * g = find_group(key, key_n, b);
            if (!g) return;
            // 原实现：组内（加载时过滤后截到 15）的全部词。视图：前 15 个可编码词
            for (uint32_t wi : retained(*g, b)) {
                Cand c{make_word(lat_words_[wi]), {}};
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
                if (!(typo >= 0 ? bk[0][x.end] : (bk[0][x.end] || bk[1][x.end]))) continue;
                if (++visits > opt.typo_visits) { hit = true; return; }
                key[key_n++] = x.id;
                emit(x.end, typo);
                self(self, x.end, depth + 1, typo);
                key_n--;
            }
            if (typo >= 0) return;
            for (int32_t t : typo_from[cur]) {
                const TypoSyl & e = out.syls[t];
                if (!bk[0][e.end]) continue;
                if (++visits > opt.typo_visits) { hit = true; return; }
                key[key_n++] = e.syl;
                emit(e.end, t);
                self(self, e.end, depth + 1, t);
                key_n--;
            }
        };
        dfs(dfs, u, 0, -1);
        if (hit) out.stats.visit_cap_hits++;
        if (use_init) {
            for (const auto & ie : init[u]) {
                if (!ctx_ok(u, ie.first) || cands.count(ie.first)) continue;
                if (!has_initial(ie.second, b)) continue;
                auto it = lat_initial_.find(ie.second);
                if (it == lat_initial_.end()) continue;
                std::vector<LatticeWord> ws;
                append_words(it->second.begin, it->second.count, keep, b, &ws);
                for (auto & w : ws) cands[ie.first].push_back({std::move(w), {WordSource::Context, -2, 0}});
            }
        }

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
                auto better = [](const Cand & a, const Cand & bb) {
                    if (a.s.kind != bb.s.kind) return a.s.kind == WordSource::Context;
                    if (a.s.cost != bb.s.cost) return a.s.cost < bb.s.cost;
                    return a.w.weight > bb.w.weight;
                };
                if (o.s.kind == WordSource::Typo || c.s.kind == WordSource::Typo) out.stats.typo_merged++;
                if (better(c, o)) o = std::move(c);
            }
            std::vector<Cand> ctx, typ;
            for (auto & c : keep_c) (c.s.kind == WordSource::Context ? ctx : typ).push_back(std::move(c));
            std::stable_sort(ctx.begin(), ctx.end(), [](const Cand & a, const Cand & bb) { return a.w.weight > bb.w.weight; });
            std::stable_sort(typ.begin(), typ.end(), [&](const Cand & a, const Cand & bb) {
                if (!opt.typo_by_weight && a.s.cost != bb.s.cost) return a.s.cost < bb.s.cost;
                return a.w.weight > bb.w.weight;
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
    if (opt.apply_prior)
        for (size_t u = 0; u < out.lat.size(); u++)
            for (size_t j = 0; j < out.lat[u].size(); j++)
                for (size_t i = 0; i < out.lat[u][j].words.size(); i++)
                    if (out.src[u][j][i].kind == WordSource::Typo)
                        out.lat[u][j].words[i].prior -= opt.prior_scale * out.src[u][j][i].cost;
    std::vector<char> lf(N + 1, 0);
    lf[0] = 1;
    for (size_t u = 0; u < N; u++)
        if (lf[u]) for (const auto & sp : out.lat[u]) lf[sp.end] = 1;
    if (!lf[N]) { out.lat.clear(); out.src.clear(); }
    return out;
}

TypoLattice LexiconSnapshot::typo_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                          const Keyboard & kb, const TypoOptions & opt, size_t * rejected) const {
    if (rejected) *rejected = 0;
    TypoLattice tl = lex_->build_lattice_typo(input, max_homophones, max_abbrev, kb, opt, model_.get());
    if (!model_) return tl;
    // 编码失败的词须连同 src 一起删，保持平行；正常应为 0
    for (size_t u = 0; u < tl.lat.size(); u++)
        for (size_t j = 0; j < tl.lat[u].size(); j++) {
            auto & ws = tl.lat[u][j].words;
            auto & ss = tl.src[u][j];
            std::vector<LatticeWord> kw;
            std::vector<WordSource> ks;
            for (size_t i = 0; i < ws.size(); i++) {
                if (model_->encode(ws[i], &ws[i].tokens)) { kw.push_back(std::move(ws[i])); ks.push_back(ss[i]); }
                else if (rejected) (*rejected)++;
            }
            ws.swap(kw);
            ss.swap(ks);
        }
    return tl;
}

}  // namespace suzu
