#include "logic/filter_config.h"

#include <algorithm>
#include <cmath>

namespace suzu::logic {

namespace {
std::optional<double> number(const ConfigReader & sc, const std::string & key) {
    auto v = sc.get_double(key);
    if (v && std::isfinite(*v)) return v;
    return std::nullopt;
}
}  // namespace

FilterConfig FilterConfig::load(const ConfigReader & sc) {
    FilterConfig c;
    if (auto d = sc.get_string("translator/dictionary"); d && !d->empty()) c.dict = *d;
    if (auto p = sc.get_string("llm_rerank/code_pattern")) c.code_pattern = *p;
    if (auto v = number(sc, "llm_rerank/expected_length_weight")) c.expected_length_weight = std::max(0.0, *v);
    if (auto v = number(sc, "llm_rerank/freq_beta")) c.freq_beta = std::max(0.0, *v);
    if (auto v = number(sc, "llm_rerank/pair_gamma")) c.pair_gamma = std::max(0.0, *v);
    if (auto v = number(sc, "llm_rerank/corr_gamma")) c.corr_gamma = std::max(0.0, *v);
    if (auto v = number(sc, "llm_rerank/gate_margin")) c.gate_margin = std::max(0.0, *v);
    if (auto v = number(sc, "llm_rerank/gate_margin_short")) c.gate_margin_short = std::max(0.0, *v);
    if (auto v = sc.get_int("llm_rerank/max_candidates")) c.max_candidates = *v;
    if (auto v = sc.get_int("llm_rerank/sentence_max_candidates")) c.sentence_max_candidates = *v;
    if (auto v = number(sc, "llm_rerank/fuzzy_penalty")) c.fuzzy_penalty = std::max(0.0, *v);
    if (auto v = sc.get_int("llm_rerank/scan_limit")) c.scan_limit = *v;
    if (auto v = sc.get_bool("llm_rerank/stage2")) c.stage2 = *v;
    if (auto v = sc.get_int("llm_rerank/stage2_context_chars")) c.stage2_context_chars = *v;
    if (auto v = sc.get_int("llm_rerank/stage2_min_rest")) c.stage2_min_rest = *v;
    if (auto v = sc.get_string("llm_rerank/badge")) c.badge = *v;
    if (auto v = sc.get_string("llm_rerank/badge2")) c.badge2 = *v;
    if (auto v = sc.get_bool("llm_rerank/badge_dim")) c.badge_dim = *v;
    if (auto v = sc.get_bool("llm_rerank/generate")) c.generate = *v;
    if (auto v = sc.get_int("llm_rerank/gen_k")) c.gen_k = std::max(1, *v);
    if (auto v = sc.get_int("llm_rerank/lattice_beam")) c.lattice_beam = std::max(0, std::min(8, *v));
    if (auto v = sc.get_int("llm_rerank/lattice_min_chars")) c.lattice_min_chars = std::max(2, *v);
    if (auto v = sc.get_int("llm_rerank/lattice_homophones")) c.lattice_homophones = std::max(1, std::min(15, *v));
    if (auto v = sc.get_int("llm_rerank/lattice_abbrev")) c.lattice_abbrev = std::max(0, std::min(60, *v));
    if (auto v = sc.get_int("llm_rerank/lattice_budget_ms")) c.lattice_budget_ms = std::max(1, *v);
    if (auto v = sc.get_int("llm_rerank/score_budget_ms")) c.score_budget_ms = std::max(0, *v);
    if (auto v = sc.get_bool("llm_rerank/lattice_async")) c.lattice_async = *v;
    if (auto v = sc.get_int("llm_rerank/long_sentence_chars")) c.long_sentence_chars = std::max(2, *v);
    if (auto v = sc.get_int("llm_rerank/long_sentence_keep")) c.long_sentence_keep = std::max(0, *v);
    if (auto v = sc.get_int("llm_rerank/sentence_keep")) c.sentence_keep = std::max(0, *v);
    if (auto v = sc.get_bool("llm_rerank/mixed")) c.mixed = *v;
    if (auto v = sc.get_int("llm_rerank/mixed_budget_ms")) c.mixed_budget_ms = std::max(1, *v);
    if (auto v = sc.get_bool("llm_rerank/mixed_async")) c.mixed_async = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_margin")) c.mixed_margin = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_dict_letter")) c.mixed_opts.dict_letter = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_unk_letter")) c.mixed_opts.unk_letter = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_edge")) c.mixed_opts.edge = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_cap_pinyin")) c.mixed_opts.cap_pinyin = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_case_variant")) c.mixed_opts.case_variant = *v;
    if (auto v = sc.get_bool("llm_rerank/mixed_lower")) c.mixed_lower = *v;
    if (auto v = sc.get_bool("llm_rerank/mixed_ambiguous")) c.mixed_ambiguous = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_lower_show")) c.mixed_lower_show = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_lower_first")) c.mixed_lower_first = *v;
    if (auto v = sc.get_bool("llm_rerank/mixed_debug")) c.mixed_debug = *v;
    // 设置页的“混输模式”：0 关闭，1 仅大写开头，2 大小写。有这一项时以它为准，没有时沿用 mixed、mixed_lower 两个开关
    if (auto v = sc.get_int("llm_rerank/mixed_mode")) {
        c.mixed = *v > 0;
        c.mixed_lower = *v >= 2;
    }
    if (auto v = sc.get_bool("llm_rerank/typo")) c.typo = *v;
    if (auto v = sc.get_double("llm_rerank/typo_threshold")) c.typo_threshold = *v;
    if (auto v = sc.get_double("llm_rerank/typo_first")) c.typo_first = *v;
    if (auto v = sc.get_int("llm_rerank/typo_budget_ms")) c.typo_budget_ms = std::max(1, *v);
    if (auto v = sc.get_int("llm_rerank/typo_min_chars")) c.typo_min_chars = std::max(2, *v);
    if (auto v = sc.get_int("llm_rerank/typo_keep")) c.typo_keep = std::max(0, std::min(30, *v));
    if (auto v = sc.get_int("llm_rerank/typo_beam_corr")) c.typo_beam_corr = std::max(1, std::min(8, *v));
    if (auto v = sc.get_bool("llm_rerank/typo_debug")) c.typo_debug = *v;
    if (auto v = sc.get_bool("llm_rerank/mixed_lower_base")) c.mixed_lower_base = *v;
    if (auto v = sc.get_double("llm_rerank/mixed_lower_extra")) c.mixed_opts.lower_extra = *v;
    if (auto v = sc.get_int("llm_rerank/mixed_ctx_mode")) c.mixed_opts.ctx_mode = *v;
    for (const auto & f : UnifiedParams::fields())
        if (auto v = sc.get_double(std::string("llm_rerank/unified/") + f.name); v && !std::isnan(*v)) c.uni.*f.at = *v;
    if (auto v = sc.get_bool("llm_rerank/debug_latency")) c.debug_latency = *v;
    return c;
}

}  // namespace suzu::logic
