// 候选排序解释（离线开发工具）：只在编译时定义 SUZU_RANK_EXPLAIN=1 且测试程序装上接收器时记录。
// 默认构建不定义这个宏，下面的观察点全部编译掉；定义了宏但接收器为空时也不记录。
// 这里只存数据，不写文件、不联网，排序、门控、学习与日志都不受影响。
// 记录的数值全部取自生产代码当场算出的结果（unified_order 的总分、unified_score 的分项、unified_gate_top 的判定）。
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "logic/candidate.h"
#include "logic/rank_unified.h"

namespace suzu::logic {

// 一个候选在某一步的快照
struct ExplainItem {
    std::string text, type, comment;
    size_t start = 0, end = 0;
    int src = -1;
    bool pinned = false;
};

struct ExplainStep {
    std::string name;
    std::vector<ExplainItem> items;
};

// 打分池里的一个候选（RFeat 加上当场的分项与总分）
struct ExplainFeat {
    std::string text, type, kind;   // kind：n 原生、b 原生且被生成、g 生成、l 词图、s 拼接
    int src = -1;
    size_t start = 0, end = 0;
    std::optional<int> o, mr, gr, inr, dw;
    std::optional<double> q;
    std::optional<int> ro;          // rank_hints.ro 里的提升前名次（提示无效或没有这个词时为空）
    Feat f;
    bool gen = false, spl = false;
    UnifiedTerms terms;             // λ 排序下的分项（unified_score 当场记录）
    double total = 0;               // λ 排序下的总分（unified_order 返回）
    UnifiedTerms terms0;            // λ=0 基准下的分项
    double total0 = 0;
};

struct ExplainStage2 {
    bool considered = false;        // 走到了第二阶段的判断
    // 进入条件逐项（与过滤器里的 if 同一组表达式）
    bool c_model = false, c_lam = false, c_prefix = false, c_ctx = false, c_o1 = false, c_english = false,
         c_cfg = false, c_opt = false, c_shrink = false, c_rest = false;
    bool entered = false;
    bool have_w2 = false, cache_hit = false, same_as_o1 = false, cmp = false;
    std::optional<double> s_n, s_x;
    bool win = false;
    std::string placement;          // first、second、none
    std::string w1, text;
};

struct RankExplain {
    // begin()
    std::string input;
    int glyph_dropped = 0;
    int np = 0;                     // 置顶候选数
    std::vector<ExplainItem> mapped;
    bool ok = true;                 // inner 没抛异常
    std::vector<ExplainStep> steps; // 按发生顺序
    bool mixed_lower_applied = false, typo_applied = false;
    int pin_dedup_dropped = 0, long_dropped = 0, glyph_tail_dropped = 0;

    // inner()
    std::string skip;               // 空 = 走完统一排序；否则为提前返回的原因码
    bool shrinking = false, use_model_initial = false, code_match = true, gen_off = false;
    std::vector<std::pair<size_t, std::vector<int>>> groups;   // 终点 → 组内候选在 body 里的位次（1 起）
    std::optional<size_t> best_e;
    std::vector<int> full_pos;
    int kmax = 0, n = 0;
    std::string s1;
    bool has_model = false;
    std::vector<std::string> model_rank;
    UnifiedParams cfg_uni, p;
    bool sw_recent_off = false, sw_pairs_off = false, sw_corr_off = false;
    bool hints_valid = false, hints_input_match = false;
    int hn = 0, cc = 0, input_len = 0;
    bool ctx_empty = true;
    double lam = 0;
    double smax = 0, smax0 = 0;
    std::vector<ExplainFeat> feats;
    std::vector<int> order_lam;     // unified_order(λ) 的下标（门控前）
    std::vector<int> order_base;    // unified_order(0) 的下标
    int base_top = -1;
    GateTrace gate;
    std::vector<int> order_gated;   // 门控后的下标
    bool order_recheck_ok = true;   // 观察点重算的顺序与生产代码一致
    bool total_recheck_ok = true;   // 分项与总分一致（unified_score 与 unified_order 的总分逐个相等）
    ExplainStage2 stage2;
    std::string badge_on;           // 挂了标记的首位文字
    std::string bt;
};

// 测试程序装上时记录一次 begin()；为空时什么都不做
RankExplain *& rank_explain_sink();

}  // namespace suzu::logic
