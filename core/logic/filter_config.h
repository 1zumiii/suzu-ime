// AI 重排过滤器的配置（方案的 llm_rerank 节点），各键的含义见 rerank_filter.cpp 开头。
#pragma once
#include <optional>
#include <string>

#include "logic/ai_backend.h"
#include "logic/host.h"
#include "logic/rank_unified.h"

namespace suzu::logic {

struct FilterConfig {
    std::string code_pattern = "[a-z]{2,}";
    int max_candidates = 10;
    int sentence_max_candidates = 16;
    double freq_beta = 1.5;
    double pair_gamma = 1.5;
    double corr_gamma = 3.0;
    int scan_limit = 80;
    double fuzzy_penalty = 3.0;
    bool stage2 = true;
    int stage2_context_chars = 8;
    int stage2_min_rest = 4;
    bool generate = true;
    int gen_k = 10;
    std::optional<int> lattice_beam;   // 空 = 按平台默认：桌面 2、Android 1；0 = 关闭
    int lattice_min_chars = 6;
    int lattice_homophones = 7;
    int lattice_budget_ms = 80;
    int score_budget_ms = 0;        // 打分与生成每次的时限；0 = 沿用后端默认（桌面 40 ms）
    bool lattice_async = true;      // 整句词图异步补刷：超时后后台算完再刷新候选（设置项，默认开）
    bool mixed = true;
    int mixed_budget_ms = 120;
    bool mixed_async = false;       // 显式开启中英混输异步补刷（默认关）
    double mixed_margin = 0;
    MixedOptions mixed_opts;
    bool mixed_lower = true;
    bool mixed_ambiguous = false;   // 高歧义英文识别（设置项，默认关）：wozaixiebug 这类能整串切成全拼的输入也走小写混输
    double mixed_lower_show = 1;
    double mixed_lower_first = 8;
    bool mixed_lower_base = true;   // 小写混输的基线取 max(词图纯中文分, 中文首选的模型分)
    bool mixed_debug = false;
    // 键盘误触纠错：纠错整句的模型分差 / 纠错代价 >= typo_threshold 时显示，>= typo_first 时排到首位
    bool typo = true;
    double typo_threshold = 1.85;
    double typo_first = 3.0;       // 不到这个比值的纠错放第二位，不顶掉原来的首位
    int typo_budget_ms = 60;
    int typo_min_chars = 3;
    int typo_keep = 7;
    int typo_beam_corr = 1;
    bool typo_debug = false;
    int lattice_abbrev = 0;
    int long_sentence_chars = 6;
    int long_sentence_keep = 2;
    int sentence_keep = 2;   // 覆盖全串的整句候选最多显示几条，不分字数；0 为不限
    std::string badge = "◇";
    bool badge_dim = true;
    std::string badge2 = "◈";
    bool debug_latency = false;
    std::optional<std::string> dict;   // translator/dictionary
    UnifiedParams uni;

    // 回放数据里记下的旧融合参数（rp.cfg），统一排序不再使用
    double gate_margin = 0, gate_margin_short = 0, expected_length_weight = 0;

    static FilterConfig load(const ConfigReader & sc);
};

}  // namespace suzu::logic
