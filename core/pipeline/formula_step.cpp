#include "pipeline/formula_step.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <limits>
#include <unordered_map>

#include "logic/rerank_filter.h"
#include "logic/shuangpin.h"
#include "logic/t9.h"

namespace suzu::pipeline {

void FormulaStep::idle(logic::SessionHost & host, logic::SessionState & st) {
    inserted_.clear();
    inserted_end_ = 0;
    if (composing_) {
        // 离开组字（取消或普通上屏结束）：仅保留刚通过公式上屏建立的下一段上文映射
        if (!committed_) st.formula_ctx.clear();
        composing_ = committed_ = false;
        submitted_.clear();
        snap_.reset();
        span_ = {};
    }
    logic::shared().formulas.refresh(host.user_dir());
}

void FormulaStep::begin(logic::SessionHost & host) {
    inserted_.clear();
    inserted_end_ = 0;
    if (composing_) return;
    composing_ = true;
    committed_ = false;
    span_ = {};
    static std::atomic<uint64_t> next_generation{0};
    gen_ = ++next_generation;
    submitted_.clear();
    logic::shared().formulas.refresh(host.user_dir());
    snap_ = logic::shared().formulas.current();
}

void FormulaStep::committed(const Entry * e, logic::SessionHost & host, logic::SessionState & st) {
    committed_ = e && e->cand.type == "formula" && !e->formula_semantic.empty() && !host.get_option("ai_no_log");
    if (committed_) st.formula_ctx = {e->cand.text, e->formula_semantic, true, &host};
    else st.formula_ctx.clear();
}

void FormulaStep::apply(std::vector<Entry> & list, const Query & q, logic::SessionHost & host, logic::SessionState & st, logic::AiBackend * ai) {
    const std::string & raw = q.raw, & compact = q.compact;
    const auto & cold = q.cold;
    if (!snap_ || snap_->empty()) return;
    if (list.empty() || q.partly_picked || raw.empty() || host.get_option("ascii_mode")) return;
    if (host.get_option("ai_no_log") || !logic::shuangpin::active_scheme(host.schema_id(), host.config()).empty()) return;
    if (logic::t9::active(host.config())) return;
    // 光标离开末尾时作废当前片段（v0.3 §1）；要求没有已选前段（菜单起点为 0）
    if (!q.caret_at_end || list[0].cand.start != 0) {
        span_ = {};
        return;
    }

    const bool ai_on = host.get_option("ai_rerank");
    const bool restricted = host.get_option("ai_no_log");
    std::string base_ctx;
    if (ai_on && !restricted) {
        base_ctx = logic::session_context(host, st, ai);
    }

    const std::string scope = std::to_string(gen_) + ":" + std::to_string(snap_->version);
    bool any_pending_async = false;
    std::unordered_map<std::string, std::vector<std::string>> segment_options;
    auto translate_segment = [&](const std::string & seg_raw, const std::string & ctx_before) -> std::string {
        if (seg_raw.empty()) return {};
        bool ok = false;
        auto q = host.query(seg_raw, logic::QuerySegment::Abc, 8, ok);
        if (!ok || q.empty()) return {};
        std::vector<std::string> full_cands;
        for (const auto & c : q) {
            if (c.end == seg_raw.size() && !c.text.empty()) {
                if (std::find(full_cands.begin(), full_cands.end(), c.text) == full_cands.end()) {
                    full_cands.push_back(c.text);
                }
            }
        }
        if (full_cands.empty()) return {};
        segment_options.emplace(seg_raw, full_cands);
        if (ai_on && !restricted && !ctx_before.empty() && full_cands.size() >= 2 && ai && ai->is_ready()) {
            std::string key = scope + "|segment|" + seg_raw + "|" + ctx_before;
            for (const auto & text : full_cands) key += '\x1e' + text;
            auto ao = ai->score_async(ctx_before, full_cands, key, submitted_.insert(key).second);
            if (ao.state == logic::AsyncScoreOutcome::State::Ready) {
                double best_sc = -std::numeric_limits<double>::infinity();
                size_t best_idx = 0;
                bool has_valid = false;
                for (size_t i = 0; i < full_cands.size(); ++i) {
                    auto it = ao.scores.find(full_cands[i]);
                    if (it == ao.scores.end()) continue;
                    if (!std::isfinite(it->second) || it->second <= -1e8) continue;
                    if (!has_valid || it->second > best_sc) {
                        best_sc = it->second;
                        best_idx = i;
                        has_valid = true;
                    }
                }
                if (has_valid) return full_cands[best_idx];
            } else if (ao.state == logic::AsyncScoreOutcome::State::Pending) {
                any_pending_async = true;
            }
        }
        return full_cands[0];
    };

    std::unordered_map<std::string, std::string> prefix_cache;
    auto resolve_prefix = [&](const std::string & p_raw) -> std::string {
        auto it = prefix_cache.find(p_raw);
        if (it != prefix_cache.end()) return it->second;
        std::string txt = translate_segment(p_raw, base_ctx);
        prefix_cache[p_raw] = txt;
        return txt;
    };

    logic::FormulaEvalInput eval_in;
    eval_in.raw_input = raw;
    eval_in.ai_enabled = ai_on;
    eval_in.restricted = restricted;
    eval_in.model_context = base_ctx;
    eval_in.scope = scope;
    eval_in.submitted = &submitted_;

    logic::FormulaMatchResult m;
    try {
        m = logic::evaluate_formula_in_sentence(*snap_, eval_in, span_,
                                                host, ai, resolve_prefix);
    } catch (const std::exception &) {
        return;
    }
    if (!m.matched || m.surface.empty()) {
        span_ = {};
        return;
    }

    // 记录当前有效命中区间（供后续续打优先沿用）
    span_ = {true, m.span_start, m.span_end};
    if (m.pending_async) any_pending_async = true;

    std::string prefix_text;
    if (!m.prefix_raw.empty()) {
        prefix_text = resolve_prefix(m.prefix_raw);
        if (prefix_text.empty()) return;
    }

    std::string suffix_text;
    if (!m.suffix_raw.empty()) {
        const std::string & span_sem = m.semantic.empty() ? m.surface : m.semantic;
        const std::string mid_ctx = base_ctx + prefix_text + span_sem;
        suffix_text = translate_segment(m.suffix_raw, mid_ctx);
        // 后段暂未闭合（例如末尾是未完成音节 zh）时保留普通候选，不伪造整句，也不清空 span_
        if (suffix_text.empty()) {
            if (any_pending_async) host.set_property("_suzu_stale", "1");
            return;
        }
    }

    if (any_pending_async) {
        host.set_property("_suzu_stale", "1");
    }

    const std::string full_surface = prefix_text + m.surface + suffix_text;
    const std::string full_semantic =
        (!m.semantic.empty() && m.semantic != m.surface) ? (prefix_text + m.semantic + suffix_text) : std::string();

    // 缺字过滤与隐藏过滤
    logic::Shared & sh = logic::shared();
    if (sh.glyph.bad(full_surface)) return;
    const std::string span_raw_str = raw.substr(m.span_start, m.span_end - m.span_start);
    if (cold && (cold(full_surface, compact) || cold(m.surface, span_raw_str))) return;

    // 构造首位判定视图（保留普通候选真实来源）
    std::vector<logic::FormulaNormalCandView> views;
    views.reserve(list.size());
    for (const auto & e : list) {
        logic::FormulaNormalCandView v;
        v.text = e.cand.text;
        v.type = e.cand.type;
        v.start = e.cand.start;
        v.end = e.cand.end;
        v.pinned = e.cand.pinned;
        v.protected_mapping = (e.origin == Origin::Derived || e.cand.type == "emoji");
        v.confirmed_split = (e.cand.type == "sentence" &&
                             (e.origin == Origin::Rime || e.origin == Origin::Suzu));
        v.confirmed_whole_word = (e.origin == Origin::Rime &&
                                  (e.cand.type == "phrase" || e.cand.type == "user_phrase"));
        views.push_back(std::move(v));
    }

    auto dec = logic::decide_formula_position(views, full_surface, raw.size());
    if (!dec.insert) return;

    // 句内命中时额外在公式区间本身检查自然叠词与词库整词保护，避免加前后文绕过保护（v0.3 §4.1）
    size_t insert_pos = dec.position;
    if (insert_pos == 0 && (!m.prefix_raw.empty() || !m.suffix_raw.empty())) {
        bool span_ok = false;
        auto span_q = host.query(span_raw_str, logic::QuerySegment::Abc, 8, span_ok);
        // 独立查询的首选未必是整句采用的文字。只在普通首选能拆成已验证的
        // 前段、完整散拼片段和后段时允许抢首位，无法对齐时保留普通首选。
        bool split = false;
        if (span_ok) {
            for (const auto & c : span_q) {
                if (c.start || c.end != span_raw_str.size() || c.text.empty()) continue;
                // 普通句和公式句的前后段可能选中不同同音词，按各段完整候选对齐。
                const auto & top = views.front().text;
                const auto & left = segment_options[m.prefix_raw];
                const auto & right = segment_options[m.suffix_raw];
                auto aligns = [&](const std::string & prefix) {
                    const size_t pos = prefix.size() + c.text.size();
                    if (top.compare(0, prefix.size(), prefix) != 0 ||
                        top.compare(prefix.size(), c.text.size(), c.text) != 0) return false;
                    if (m.suffix_raw.empty()) return top.size() == pos;
                    return std::find(right.begin(), right.end(), top.substr(pos)) != right.end();
                };
                if (m.prefix_raw.empty() ? !aligns("") : !std::any_of(left.begin(), left.end(), aligns)) continue;
                split = c.type == "sentence" && !logic::is_natural_reduplication(c.text);
                if (!split) break;
            }
        }
        if (!split) insert_pos = 1;
    }

    Entry fe;
    fe.cand.text = full_surface;
    fe.cand.type = "formula";
    fe.cand.start = 0;
    fe.cand.end = raw.size();
    fe.cand.src = -1;
    fe.menu_index = -1;
    fe.origin = Origin::Suzu;
    fe.formula_semantic = full_semantic;
    fe.formula_rule_id = m.rule_id;

    const size_t pos = std::min(insert_pos, list.size());
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(pos), std::move(fe));
    inserted_ = full_surface;
    inserted_end_ = raw.size();
}

}  // namespace suzu::pipeline
