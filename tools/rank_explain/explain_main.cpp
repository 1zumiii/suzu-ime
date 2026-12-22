// 候选排序解释工具的驱动（离线开发工具，不进产品）。
// 从标准输入读合成用例脚本，用真实业务层（logic::RerankFilter，假宿主与假模型）跑一次重排，
// 每个用例在标准输出写一行 JSON。编译时定义 SUZU_RANK_EXPLAIN=1 才有逐步解释；不定义时只输出最终顺序，
// 用来和开了观察点的构建对照。另有回放模式（rcase）：只吃匿名的数值特征，调用同一套 unified_* 函数。
//
// 脚本每行一条命令，字段用 Tab 分隔，见 rank_explain.py 的 to_script()。
// 只在 tmp/ 下的模拟用户目录里写个人词对（pair_init）；不读真实用户目录、不联网。
#include <cmath>
#include <filesystem>
#include <cstdio>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../../core/logic/tests/fakes.h"
#include "logic/rank_unified.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"
#include "pipeline/rerank_ledger.h"
#if SUZU_RANK_EXPLAIN
#include "logic/rank_explain.h"
#endif

using namespace suzu::logic;

namespace {

// ---------------------------------------------------------------- 最小 JSON 输出（浮点数按 %.17g，保留全部精度）
struct J {
    std::string s;
    std::vector<bool> first{true};
    void sep() {
        if (!first.back()) s += ",";
        first.back() = false;
    }
    void key(const std::string & k) { sep(); str_raw(k); s += ":"; first.back() = true; }
    void str_raw(const std::string & v) {
        s += '"';
        for (unsigned char c : v) {
            if (c == '"') s += "\\\"";
            else if (c == '\\') s += "\\\\";
            else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); s += b; }
            else s += static_cast<char>(c);
        }
        s += '"';
    }
    void val_prefix() {
        if (!first.back()) s += ",";
        first.back() = false;
    }
    J & obj() { val_prefix(); s += "{"; first.push_back(true); return *this; }
    J & arr() { val_prefix(); s += "["; first.push_back(true); return *this; }
    J & end_obj() { s += "}"; first.pop_back(); return *this; }
    J & end_arr() { s += "]"; first.pop_back(); return *this; }
    J & k(const std::string & name) {
        if (!first.back()) s += ",";
        str_raw(name);
        s += ":";
        first.back() = true;   // 下一个值不再加逗号
        return *this;
    }
    J & v(const std::string & x) { val_prefix(); str_raw(x); return *this; }
    J & v(const char * x) { return v(std::string(x)); }
    J & v(bool b) { val_prefix(); s += b ? "true" : "false"; return *this; }
    J & v(int x) { val_prefix(); s += std::to_string(x); return *this; }
    J & v(long long x) { val_prefix(); s += std::to_string(x); return *this; }
    J & v(size_t x) { val_prefix(); s += std::to_string(x); return *this; }
    J & num(double d) {
        val_prefix();
        if (std::isnan(d)) s += "\"nan\"";
        else if (std::isinf(d)) s += d > 0 ? "\"+inf\"" : "\"-inf\"";
        else { char b[40]; std::snprintf(b, sizeof b, "%.17g", d); s += b; }
        return *this;
    }
    J & null() { val_prefix(); s += "null"; return *this; }
    J & raw(const std::string & r) { val_prefix(); s += r; return *this; }
    template <class T> J & opt(const std::optional<T> & o) {
        if (!o) return null();
        if constexpr (std::is_floating_point_v<T>) return num(*o);
        else return v(*o);
    }
};

std::vector<std::string> split_tab(const std::string & line) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : line) {
        if (c == '\t') { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

std::optional<double> opt_num(const std::string & x) {
    if (x == "NA" || x.empty()) return std::nullopt;
    return std::stod(x);
}

void items_json(J & j, const std::vector<Cand> & v) {
    j.arr();
    for (const auto & c : v) {
        j.obj();
        j.k("text").v(c.text).k("type").v(c.type).k("comment").v(c.comment).k("start").v(c.start).k("end").v(c.end);
        j.k("src").v(c.src).k("pinned").v(c.pinned).k("shadow").v(c.shadow);
        j.end_obj();
    }
    j.end_arr();
}

void params_json(J & j, const UnifiedParams & p) {
    j.obj();
    for (const auto & f : UnifiedParams::fields()) j.k(f.name).num(p.*f.at);
    j.end_obj();
}

void terms_json(J & j, const UnifiedTerms & t) {
    j.obj();
    j.k("prior").num(t.prior).k("beta").num(t.beta).k("model").num(t.model).k("fb").num(t.fb).k("pg").num(t.pg);
    j.k("cg").num(t.cg).k("mu").num(t.mu).k("fuzzy").num(t.fuzzy).k("stick").num(t.stick).k("qa").num(t.qa);
    j.k("base").num(t.base).k("slip").num(t.slip);
    j.k("weird").v(t.weird).k("model_on").v(t.model_on).k("model_missing").v(t.model_missing).k("beta_on").v(t.beta_on);
    j.end_obj();
}

void feat_json(J & j, const Feat & f) {
    j.obj();
    j.k("r").v(f.r).k("dw").opt(f.dw).k("s").opt(f.s).k("wd").v(f.wd).k("fq").num(f.fq).k("pr").num(f.pr);
    j.k("ch").num(f.ch).k("rec").num(f.rec).k("fz").v(f.fz).k("stk").v(f.stk).k("q").opt(f.q);
    j.k("base"); if (f.base) j.num(f.base->total); else j.null();
    j.k("slip"); if (f.base) j.num(f.base->slip); else j.null();
    j.k("composed").v(f.composed);
    j.end_obj();
}

void gate_json(J & j, const GateTrace & g) {
    j.obj();
    j.k("evaluated").v(g.evaluated).k("lam").num(g.lam).k("gate").num(g.gate).k("reason").v(g.reason);
    j.k("s1").opt(g.s1).k("s0").opt(g.s0).k("diff").opt(g.diff).k("moved").v(g.moved);
    j.end_obj();
}

void ints_json(J & j, const std::vector<int> & v) {
    j.arr();
    for (int x : v) j.v(x);
    j.end_arr();
}

#if SUZU_RANK_EXPLAIN
void explain_json(J & j, const RankExplain & e) {
    j.obj();
    j.k("input").v(e.input).k("glyph_dropped").v(e.glyph_dropped).k("np").v(e.np).k("ok").v(e.ok);
    j.k("mapped").arr();
    for (auto & m : e.mapped) j.obj().k("text").v(m.text).k("type").v(m.type).k("src").v(m.src).end_obj();
    j.end_arr();
    j.k("steps").arr();
    for (auto & st : e.steps) {
        j.obj().k("name").v(st.name).k("items").arr();
        for (auto & it : st.items) {
            j.obj().k("text").v(it.text).k("type").v(it.type).k("comment").v(it.comment).k("start").v(it.start);
            j.k("end").v(it.end).k("src").v(it.src).k("pinned").v(it.pinned).end_obj();
        }
        j.end_arr().end_obj();
    }
    j.end_arr();
    j.k("mixed_lower_applied").v(e.mixed_lower_applied).k("typo_applied").v(e.typo_applied);
    j.k("pin_dedup_dropped").v(e.pin_dedup_dropped).k("long_dropped").v(e.long_dropped);
    j.k("glyph_tail_dropped").v(e.glyph_tail_dropped);
    j.k("skip").v(e.skip).k("shrinking").v(e.shrinking).k("use_model_initial").v(e.use_model_initial);
    j.k("code_match").v(e.code_match).k("gen_off").v(e.gen_off);
    j.k("groups").arr();
    for (auto & [end, g] : e.groups) { j.obj().k("end").v(end).k("pos"); ints_json(j, g); j.end_obj(); }
    j.end_arr();
    j.k("best_e");
    if (e.best_e) j.v(*e.best_e); else j.null();
    j.k("full_pos"); ints_json(j, e.full_pos);
    j.k("kmax").v(e.kmax).k("n").v(e.n).k("s1").v(e.s1).k("has_model").v(e.has_model);
    j.k("model_rank").arr();
    for (auto & w : e.model_rank) j.v(w);
    j.end_arr();
    j.k("cfg_uni"); params_json(j, e.cfg_uni);
    j.k("p"); params_json(j, e.p);
    j.k("sw_recent_off").v(e.sw_recent_off).k("sw_pairs_off").v(e.sw_pairs_off).k("sw_corr_off").v(e.sw_corr_off);
    j.k("hints_valid").v(e.hints_valid).k("hints_input_match").v(e.hints_input_match);
    j.k("hn").v(e.hn).k("cc").v(e.cc).k("input_len").v(e.input_len).k("ctx_empty").v(e.ctx_empty);
    j.k("lam").num(e.lam).k("smax").num(e.smax).k("smax0").num(e.smax0);
    j.k("feats").arr();
    for (auto & f : e.feats) {
        j.obj();
        j.k("text").v(f.text).k("type").v(f.type).k("kind").v(f.kind).k("src").v(f.src).k("start").v(f.start);
        j.k("end").v(f.end).k("o").opt(f.o).k("mr").opt(f.mr).k("gr").opt(f.gr).k("inr").opt(f.inr);
        j.k("dw").opt(f.dw).k("q").opt(f.q).k("ro").opt(f.ro).k("gen").v(f.gen).k("spl").v(f.spl);
        j.k("f"); feat_json(j, f.f);
        j.k("terms"); terms_json(j, f.terms);
        j.k("total").num(f.total);
        j.k("terms0"); terms_json(j, f.terms0);
        j.k("total0").num(f.total0);
        j.end_obj();
    }
    j.end_arr();
    j.k("order_lam"); ints_json(j, e.order_lam);
    j.k("order_base"); ints_json(j, e.order_base);
    j.k("base_top").v(e.base_top);
    j.k("gate"); gate_json(j, e.gate);
    j.k("order_gated"); ints_json(j, e.order_gated);
    j.k("order_recheck_ok").v(e.order_recheck_ok).k("total_recheck_ok").v(e.total_recheck_ok);
    const auto & s = e.stage2;
    j.k("stage2").obj();
    j.k("considered").v(s.considered).k("c_model").v(s.c_model).k("c_lam").v(s.c_lam).k("c_prefix").v(s.c_prefix);
    j.k("c_ctx").v(s.c_ctx).k("c_o1").v(s.c_o1).k("c_english").v(s.c_english).k("c_cfg").v(s.c_cfg);
    j.k("c_opt").v(s.c_opt).k("c_shrink").v(s.c_shrink).k("c_rest").v(s.c_rest).k("entered").v(s.entered);
    j.k("have_w2").v(s.have_w2).k("cache_hit").v(s.cache_hit).k("same_as_o1").v(s.same_as_o1).k("cmp").v(s.cmp);
    j.k("s_n").opt(s.s_n).k("s_x").opt(s.s_x).k("win").v(s.win).k("placement").v(s.placement);
    j.k("w1").v(s.w1).k("text").v(s.text);
    j.end_obj();
    j.k("badge_on").v(e.badge_on).k("bt").v(e.bt);
    j.end_obj();
}
#endif

// ---------------------------------------------------------------- 合成用例
struct LiveCase {
    std::string id, input;
    std::vector<std::string> history;
    std::map<std::string, bool> opts;
    std::map<std::string, std::string> cfg;
    std::unordered_map<std::string, std::string> reverse;
    bool ai = false;
    std::map<std::string, std::optional<double>> scores;
    std::optional<std::vector<GenWord>> gen;
    std::optional<std::vector<PathScore>> lattice;
    std::unordered_map<std::string, std::vector<Cand>> tails;
    bool hint_valid = false;
    std::optional<std::string> hint_input;
    std::vector<std::tuple<std::string, int, int>> hints;
    std::vector<Cand> cands;
    std::vector<std::string> pair_words;
    struct Choice { std::string prev, input, word; double w; };
    std::vector<Choice> choices;
    bool pair_init = false;
    bool stats = false;
    std::optional<TypoOutcome> typo;   // 键盘误触纠错的假后端结果（脚本 typo 行）
    int repeat = 1;          // 同一会话里连续跑几次（第二次起命中打分缓存）
};

std::string g_scratch;   // tmp 下的模拟用户目录（只在 pair_init 时写）

void run_live(const LiveCase & lc, bool explain_on, J & j) {
    t::FakeHost host;
    host.ud = g_scratch;
    host.sid = "rank_explain";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/badge"] = "◇";
    for (auto & [k, v] : lc.cfg) host.cfg.v[k] = v;
    host.in = lc.input;
    host.opts = lc.opts;
    host.reverse = lc.reverse;
    host.tails = lc.tails;
    t::FakeBackend fb;
    auto scores = lc.scores;
    fb.score_of = [scores](const std::string & s) -> std::optional<double> {
        auto it = scores.find(s);
        if (it == scores.end()) return std::nullopt;
        return it->second;
    };
    fb.gen = lc.gen;
    fb.lat = lc.lattice;
    fb.typo_r = lc.typo;
    Shared & sh = shared();
    sh.filter_cache.reset();
    sh.cand_cap.reset();
    sh.freq.clear();
    sh.pairs.reset_all();
    sh.select_stats_on = lc.stats;
    if (lc.pair_init) {
        sh.pairs.init(host.ud + "/recent_pairs.tsv");
        for (auto & w : lc.pair_words) sh.pairs.record(w);
        for (auto & c : lc.choices) sh.pairs.record_choice(c.prev, c.input, c.word, c.w);
    }
    auto st = std::make_unique<SessionState>();
    st->history = lc.history;
    if (lc.hint_valid) {
        st->rank_hints.valid = true;
        st->rank_hints.input = lc.hint_input ? *lc.hint_input : lc.input;
        for (auto & [t, ro, rec] : lc.hints) {
            st->rank_hints.ro.emplace(t, ro);
            if (rec) st->rank_hints.rec[t] = 1;
        }
    }
#if SUZU_RANK_EXPLAIN
    RankExplain ex;
    rank_explain_sink() = explain_on ? &ex : nullptr;
#else
    (void)explain_on;
#endif
    std::vector<Cand> out;
    suzu::pipeline::RerankLedger ledger;
    for (int rep = 0; rep < lc.repeat; rep++) {
        ledger.clear();
        RerankFilter filter(host, *st, lc.ai ? &fb : nullptr);
        size_t k = 0;
        out = filter.begin([&]() -> std::optional<Cand> {
            if (k >= lc.cands.size()) return std::nullopt;
            suzu::pipeline::Item it;
            it.cand = lc.cands[k];
            it.cand.src = static_cast<int>(k);   // Rime 菜单下标
            k++;
            return ledger.record(std::move(it));
        });
    }
#if SUZU_RANK_EXPLAIN
    rank_explain_sink() = nullptr;
#endif
    j.obj();
    j.k("mode").v("live").k("id").v(lc.id).k("explain_build").v(static_cast<bool>(SUZU_RANK_EXPLAIN));
    j.k("explain_on").v(explain_on);
    j.k("final"); items_json(j, out);
    // 下游可观察的最后一步：pipeline::RerankLedger::resolve（真实代码）把结果换回菜单下标与来源
    auto entries = ledger.resolve(out);
    j.k("ledger").arr();
    for (auto & e : entries) {
        j.obj().k("text").v(e.cand.text).k("menu_index").v(e.menu_index);
        j.k("origin").v(e.origin == suzu::pipeline::Origin::Suzu ? "suzu" : "rime").end_obj();
    }
    j.end_arr();
    j.k("select_info");
    if (st->select_info) {
        auto & si = *st->select_info;
        j.obj().k("gated").v(si.gated).k("mtop").v(si.mtop).k("bt").v(si.bt).k("ft").v(si.ft).k("of").v(si.of);
        j.k("s1").v(si.s1).k("s2").v(si.s2).k("n").v(si.n);
        j.k("post_head").v(static_cast<int>(si.post_head));
        j.k("rp");
        if (si.rp) j.raw(si.rp->encode()); else j.null();
        j.end_obj();
    } else {
        j.null();
    }
#if SUZU_RANK_EXPLAIN
    if (explain_on) { j.k("explain"); explain_json(j, ex); }
#endif
    j.end_obj();
}

// ---------------------------------------------------------------- 回放模式：只有匿名序号与数值
struct ReplayCase {
    std::string id;
    UnifiedParams p;
    int hn = 0, cc = -1, input_len = 0;
    bool use_model = false;
    std::vector<Feat> feats;
};

void run_replay(const ReplayCase & rc, J & j) {
    if (rc.feats.empty()) throw std::runtime_error("empty replay group");
    const double lam = unified_lam(rc.p, rc.hn, rc.input_len, rc.use_model, rc.cc);
    std::vector<Feat> fv = rc.feats;
    for (size_t i = 0; i < fv.size(); i++) fv[i].id = static_cast<int>(i);
    fill_base(fv, rc.p);
    const Ordered o = unified_order(fv, rc.p, lam);
    const Ordered o0 = unified_order(fv, rc.p, 0);
    std::vector<int> sorted = o.idx;
    const int base_top = lam > 0 ? o0.idx[0] : sorted[0];
    GateTrace gt;
    const bool moved = unified_gate_top(sorted, base_top, fv, rc.p, lam, unified_gate_for(rc.p, rc.hn, rc.cc),
#if SUZU_RANK_EXPLAIN
                                        &gt
#else
                                        nullptr
#endif
    );
    j.obj();
    j.k("mode").v("replay").k("id").v(rc.id).k("explain_build").v(static_cast<bool>(SUZU_RANK_EXPLAIN));
    j.k("lam").num(lam).k("gate_value").num(unified_gate_for(rc.p, rc.hn, rc.cc)).k("smax").num(o.smax);
    j.k("p"); params_json(j, rc.p);
    j.k("order_lam"); ints_json(j, o.idx);
    j.k("order_base"); ints_json(j, o0.idx);
    j.k("base_top").v(base_top).k("gated").v(moved);
    j.k("order_gated"); ints_json(j, sorted);
    j.k("gate"); gate_json(j, gt);
    j.k("feats").arr();
    bool same = true;
    for (size_t i = 0; i < fv.size(); i++) {
        UnifiedTerms t1, t0;
        const double a = unified_score(fv[i], rc.p, lam, o.smax, &t1);
        const double b = unified_score(fv[i], rc.p, 0, o0.smax, &t0);
        double tot = 0, tot0 = 0;
        for (size_t k = 0; k < o.idx.size(); k++) if (o.idx[k] == static_cast<int>(i)) tot = o.total[k];
        for (size_t k = 0; k < o0.idx.size(); k++) if (o0.idx[k] == static_cast<int>(i)) tot0 = o0.total[k];
        if (!(a == tot || (std::isinf(a) && std::isinf(tot)))) same = false;
        if (!(b == tot0 || (std::isinf(b) && std::isinf(tot0)))) same = false;
        j.obj().k("f"); feat_json(j, fv[i]);
        j.k("terms"); terms_json(j, t1);
        j.k("total").num(tot).k("terms0"); terms_json(j, t0);
        j.k("total0").num(tot0).end_obj();
    }
    j.end_arr();
    j.k("total_recheck_ok").v(same);
    j.end_obj();
}

}  // namespace

int main(int argc, char ** argv) {
    g_scratch = argc > 1 ? argv[1] : "tmp/rank-explain-scratch";
    std::string line;
    LiveCase lc;
    ReplayCase rc;
    bool explain_on = true;
    while (std::getline(std::cin, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto f = split_tab(line);
        const std::string & c = f[0];
        auto at = [&](size_t i) -> const std::string & {
            static const std::string empty;
            return i < f.size() ? f[i] : empty;
        };
        if (c == "case") { lc = LiveCase{}; lc.id = at(1); }
        else if (c == "explain") explain_on = at(1) == "1";
        else if (c == "input") lc.input = at(1);
        else if (c == "history") lc.history.push_back(at(1));
        else if (c == "opt") lc.opts[at(1)] = at(2) == "1";
        else if (c == "cfg") lc.cfg[at(1)] = at(2);
        else if (c == "reverse") lc.reverse[at(1)] = at(2);
        else if (c == "ai") lc.ai = at(1) == "1";
        else if (c == "score") lc.scores[at(1)] = opt_num(at(2));
        else if (c == "gen") {
            if (!lc.gen) lc.gen = std::vector<GenWord>{};
            GenWord g;
            g.w = at(1);
            g.s = std::stod(at(2));
            g.r = std::stoi(at(3));
            lc.gen->push_back(g);
        } else if (c == "lattice") {
            if (!lc.lattice) lc.lattice.emplace();
            lc.lattice->push_back({at(1), std::stod(at(2))});
        } else if (c == "tail") {
            Cand x; x.text = at(2); x.start = std::stoul(at(3)); x.end = std::stoul(at(4)); x.type = at(5);
            lc.tails[at(1)].push_back(x);
        } else if (c == "hint_valid") lc.hint_valid = at(1) == "1";
        else if (c == "hint_input") lc.hint_input = at(1);
        else if (c == "hint") lc.hints.emplace_back(at(1), std::stoi(at(2)), std::stoi(at(3)));
        else if (c == "pair_init") lc.pair_init = true;
        else if (c == "pair_record") lc.pair_words.push_back(at(1));
        else if (c == "choice") lc.choices.push_back({at(1), at(2), at(3), std::stod(at(4))});
        else if (c == "stats") lc.stats = at(1) == "1";
        else if (c == "repeat") lc.repeat = std::max(1, std::stoi(at(1)));
        else if (c == "typo") {   // typo 文字 代价 分差（NA = 精确词图为空）
            TypoOutcome t;
            t.ok = true;
            t.text = at(1);
            t.cost = std::stod(at(2));
            t.margin = opt_num(at(3));
            lc.typo = t;
        }
        else if (c == "cand") {
            Cand x;
            x.text = at(1); x.type = at(2); x.start = std::stoul(at(3)); x.end = std::stoul(at(4));
            x.pinned = at(5) == "1";
            x.quality = at(6).empty() ? 0 : std::stod(at(6));
            x.comment = at(7);
            if (auto b = opt_num(at(8))) x.base = BaseScore{*b, opt_num(at(9)).value_or(0)};
            lc.cands.push_back(x);
        } else if (c == "run") {
            J j;
            run_live(lc, explain_on, j);
            std::cout << j.s << "\n";
        } else if (c == "rcase") { rc = ReplayCase{}; rc.id = at(1); }
        else if (c == "rparam") { if (!rc.p.set(at(1), std::stod(at(2)))) { std::cerr << "unknown param " << at(1) << "\n"; return 2; } }
        else if (c == "rctx") { rc.hn = std::stoi(at(1)); rc.cc = std::stoi(at(2)); rc.input_len = std::stoi(at(3)); rc.use_model = at(4) == "1"; }
        else if (c == "rfeat") {
            Feat x;
            x.r = std::stoi(at(1)); x.s = opt_num(at(2)); x.fq = std::stod(at(3)); x.pr = std::stod(at(4));
            x.ch = std::stod(at(5)); x.rec = std::stod(at(6)); x.fz = at(7) == "1"; x.wd = at(8) == "1";
            x.stk = at(9) == "1"; x.dw = opt_num(at(10)); x.q = opt_num(at(11));
            if (auto b = opt_num(at(12))) x.base = BaseScore{*b, opt_num(at(13)).value_or(0)};
            x.composed = at(14) == "1";
            rc.feats.push_back(x);
        } else if (c == "rrun") {
            J j;
            run_replay(rc, j);
            std::cout << j.s << "\n";
        } else {
            std::cerr << "unknown command: " << c << "\n";
            return 2;
        }
    }
    return 0;
}
