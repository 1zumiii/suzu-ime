// r      候选在打分组内的 Rime 原名次（最近使用提升之前），1 起
// s      模型分；λ 为 0 时不参与。缺字候选不参与模型重排，其他无效分仍为 −∞
// dw     词在词典里的权重（词频）；单字、四字以上等不在索引里的取 dw_unknown
// λ      不用模型时为 0；随上文汉字数线性增长，lam_ctx_full 个汉字时达到 lam_max。
//        上文不足 2 个汉字时，候选不少于 nc_min_chars 个字取 lam_max，否则为 0；输入只有 1～2 个字母时再乘 lam_short
// 首位门控（top_gate）：模型把首位换成别的词时，新首位的模型分要比不用模型时的首位高出门槛以上才换。
// 有上文且候选不超过 short_chars 个字时改用 short_gate。关 AI 等价于 λ = 0。
#include "logic/rank_unified.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "logic/lua_sort.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
constexpr double kNegInf = -std::numeric_limits<double>::infinity();
}

const std::vector<UnifiedParams::Field> & UnifiedParams::fields() {
    using P = UnifiedParams;
    static const std::vector<Field> f = {
        {"alpha", &P::alpha}, {"beta", &P::beta}, {"dw_unknown", &P::dw_unknown}, {"mu", &P::mu}, {"fb", &P::fb}, {"pg", &P::pg},
        {"cg", &P::cg}, {"fp", &P::fp}, {"lam_max", &P::lam_max}, {"lam_ctx_full", &P::lam_ctx_full}, {"lam_short", &P::lam_short},
        {"top_gate", &P::top_gate}, {"short_chars", &P::short_chars}, {"short_gate", &P::short_gate}, {"nc_min_chars", &P::nc_min_chars},
        {"stick", &P::stick}, {"lk", &P::lk}, {"lc", &P::lc}, {"lu", &P::lu}, {"qa", &P::qa}, {"ba", &P::ba}, {"bm", &P::bm}, {"bs", &P::bs}, {"pw", &P::pw}, {"bw", &P::bw}};
    return f;
}

bool UnifiedParams::set(const std::string & k, double v) {
    for (const auto & f : fields()) if (k == f.name) { this->*f.at = v; return true; }
    return false;
}

int unified_chars(const std::string & t) {
    int n = utf8_len(t);
    return n < 0 ? static_cast<int>(t.size()) : n;
}

int unified_han_count(const std::string & t) { return han_count(t); }

double unified_lam(const UnifiedParams & p, int ctx_chars, int input_len, bool use_model, int cand_chars) {
    if (!use_model) return 0;
    double l;
    if (ctx_chars < 2) {
        const double need = p.nc_min_chars;
        if (cand_chars < 0 || need <= 0 || cand_chars < need) return 0;
        l = p.lam_max;
    } else {
        l = p.lam_max * std::min(1.0, (ctx_chars - 1) / std::max(1.0, p.lam_ctx_full - 1));
    }
    if (input_len <= 2) l = l * p.lam_short;
    return l;
}

#if SUZU_RANK_EXPLAIN
#define SUZU_EXPLAIN_DO(x) do { if (terms) { x; } } while (0)
#else
#define SUZU_EXPLAIN_DO(x) do { (void)terms; } while (0)
#endif

// 观察点只读已经算出的量或用与下一行完全相同的表达式求单项，不改变 t 的计算顺序
double unified_score(const Feat & f, const UnifiedParams & p, double lam, double smax, UnifiedTerms * terms) {
    SUZU_EXPLAIN_DO(*terms = UnifiedTerms{});
    if (f.oov) lam = 0;
    if (f.wd) { SUZU_EXPLAIN_DO(terms->weird = true); return kNegInf; }
    double t = f.base ? 0 : -p.alpha * std::log(static_cast<double>(f.r));
    SUZU_EXPLAIN_DO(terms->prior = t);
    if (p.beta != 0) {
        SUZU_EXPLAIN_DO(terms->beta_on = true; terms->beta = p.beta * std::log(1 + (f.dw ? *f.dw : p.dw_unknown)));
        t = t + p.beta * std::log(1 + (f.dw ? *f.dw : p.dw_unknown));
    }
    if (lam > 0) {
        SUZU_EXPLAIN_DO(terms->model_on = true);
        if (!f.s) { SUZU_EXPLAIN_DO(terms->model_missing = true); return kNegInf; }
        SUZU_EXPLAIN_DO(terms->model = lam * (*f.s - smax));
        t = t + lam * (*f.s - smax);
    }
    SUZU_EXPLAIN_DO(terms->fb = p.fb * std::log(1 + f.fq); terms->pg = p.pg * std::log(1 + f.pr);
                    terms->cg = p.cg * std::log(1 + f.ch); terms->mu = p.mu * f.rec);
    t = t + p.fb * std::log(1 + f.fq) + p.pg * std::log(1 + f.pr) + p.cg * std::log(1 + f.ch) + p.mu * f.rec;
    if (f.fz) { SUZU_EXPLAIN_DO(terms->fuzzy = -p.fp); t = t - p.fp; }
    if (f.stk) { SUZU_EXPLAIN_DO(terms->stick = p.stick); t = t + p.stick; }
    if (f.base) {
        SUZU_EXPLAIN_DO(terms->base = (p.ba * (1 - lam) + p.bm * lam) * f.base->total; terms->slip = p.bs * lam * f.base->slip;
                        terms->own = (p.pw - p.bm) * lam * f.base->own);
        t = t + (p.ba * (1 - lam) + p.bm * lam) * f.base->total + p.bs * lam * f.base->slip + (p.pw - p.bm) * lam * f.base->own;
    }
    if (p.qa != 0 && f.q) { SUZU_EXPLAIN_DO(terms->qa = p.qa * *f.q); t = t + p.qa * *f.q; }
    return t;
}

std::vector<Feat> & fill_base(std::vector<Feat> & feats, const UnifiedParams & p) {
    std::optional<BaseScore> low;
    double word = kNegInf;       // 最好的整词
    for (const auto & f : feats) {
        if (!f.base) continue;
        if (!low || f.base->total < low->total) low = BaseScore{f.base->total, 0};
        if (!f.composed) word = std::max(word, f.base->total);
    }
    if (!low) return feats;
    for (auto & f : feats) {
        if (!f.base) f.base = low;
        if (f.composed && f.s && f.base->total < word) *f.s -= p.bw * (word - f.base->total);
    }
    return feats;
}

Ordered unified_order(const std::vector<Feat> & feats, const UnifiedParams & p, double lam) {
    double smax = kNegInf;
    for (const auto & f : feats) if (f.s && *f.s > smax) smax = *f.s;
    std::vector<std::pair<int, double>> arr;
    arr.reserve(feats.size());
    for (size_t i = 0; i < feats.size(); i++) {
        if (lam > 0 && feats[i].oov) continue;
        arr.emplace_back(static_cast<int>(i), unified_score(feats[i], p, lam, smax));
    }
    // 与 Lua 的 table.sort 同一算法：总分与原名次都相同时（如名次相同的两个生成词），先后与原实现一致
    lua_sort(arr, [&](const std::pair<int, double> & a, const std::pair<int, double> & b) {
        if (a.second != b.second) return a.second > b.second;
        return feats[a.first].r < feats[b.first].r;
    });
    Ordered o;
    o.smax = smax;
    size_t next = 0;
    for (size_t i = 0; i < feats.size(); i++) {
        if (lam > 0 && feats[i].oov) {
            o.idx.push_back(static_cast<int>(i));
            o.total.push_back(unified_score(feats[i], p, 0, smax));
        } else {
            o.idx.push_back(arr[next].first);
            o.total.push_back(arr[next++].second);
        }
    }
    return o;
}

double unified_gate_for(const UnifiedParams & p, int ctx_chars, int cand_chars) {
    if (ctx_chars >= 2 && cand_chars >= 0 && cand_chars <= p.short_chars) return p.short_gate;
    return p.top_gate;
}

#if SUZU_RANK_EXPLAIN
#define SUZU_GATE_DO(x) do { if (trace) { x; } } while (0)
#else
#define SUZU_GATE_DO(x) do { (void)trace; } while (0)
#endif

bool unified_gate_top(std::vector<int> & order, int base, const std::vector<Feat> & feats, const UnifiedParams & p,
                      double lam, double gate, GateTrace * trace) {
    if (gate < 0) gate = p.top_gate;
    SUZU_GATE_DO(*trace = GateTrace{}; trace->evaluated = true; trace->lam = lam; trace->gate = gate);
    if (lam <= 0 || gate <= 0 || order.empty() || order[0] == base) {
        SUZU_GATE_DO(trace->reason = lam <= 0 ? "lam0" : gate <= 0 ? "gate0" : order.empty() ? "empty" : "same_top");
        return false;
    }
    const auto & s1 = feats[order[0]].s;
    const auto & s0 = feats[base].s;
    SUZU_GATE_DO(trace->s1 = s1; trace->s0 = s0; if (s1 && s0) trace->diff = *s1 - *s0);
    if (s1 && s0 && *s1 - *s0 >= gate) { SUZU_GATE_DO(trace->reason = "passed"); return false; }
    SUZU_GATE_DO(trace->reason = (s1 && s0) ? "below" : "missing_score");
    for (size_t i = 1; i < order.size(); i++) {
        if (order[i] == base) {
            order.erase(order.begin() + i);
            order.insert(order.begin(), base);
            SUZU_GATE_DO(trace->moved = true);
            return true;
        }
    }
    SUZU_GATE_DO(trace->reason = "base_absent");
    return false;
}

}  // namespace suzu::logic
