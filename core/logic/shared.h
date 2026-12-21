// 全进程共用的状态（原 Lua 里的模块级变量与 _G 全局量里与输入框无关的部分），以及每个会话的状态。
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/context_text.h"
#include "logic/formula_variants.h"
#include "logic/glyph_guard.h"
#include "logic/personal_pairs.h"
#include "logic/recent_words.h"
#include "logic/runtime_overrides.h"
#include "logic/select_info.h"

namespace suzu::logic {

// 本会话内的词频（仅内存，重启即清）：衰减与 librime 用户词典调频同源，按上屏次数而不是时间衰减
class SessionFreq {
public:
    void bump(const std::string & w);
    double eff(const std::string & w) const;
    void clear();

private:
    struct E { double d = 0; long long t = 0; };
    std::unordered_map<std::string, E> m_;
    long long tick_ = 0;
};

// 怪词：用户目录的 weird_words.tsv（每行一个词，后面可带 Tab 与时间戳），每 3 秒最多重读一次
class WeirdWords {
public:
    void load(const std::string & user_dir, bool force = false);
    bool has(const std::string & w) const { return set_.count(w) > 0; }

private:
    std::unordered_set<std::string> set_;
    int64_t ts_ = 0;
    bool loaded_ = false;
};

// 第一阶段打分缓存：按“上文 + 候选列表”缓存，同时存第二阶段的结果
struct FilterCache {
    std::string key;
    std::vector<std::string> result;
    std::optional<std::unordered_map<std::string, double>> scores;
    struct S2 { std::string w1, rest; std::optional<std::string> w2; };
    std::optional<S2> s2;
    struct S2c { std::string key; std::optional<double> n, x; };
    std::optional<S2c> s2c;
};

struct Shared {
    std::recursive_mutex mu;            // 适配层的入口加这把锁：Lua 状态原本也是串行执行的
    PersonalPairs pairs;
    GlyphGuard glyph;
    WeirdWords weird;
    RuntimeOverrides overrides;
    FormulaStore formulas;
    SessionFreq freq;
    std::optional<FilterCache> filter_cache;
    std::optional<int> cand_cap;        // 核心一次打分的候选上限（发现不够时记下）
    long long infer_n = 0;
    bool select_stats_on = false;       // 有会话开了选词统计、训练语料或输入事件流
    // 当前方案的单字读音库（拼音贴合度、同音判断用）
    std::string reverse_dict;
    // 候选异常诊断
    std::vector<std::string> diag_ring = std::vector<std::string>(16);
    int diag_next = 0;
    int64_t diag_last = 0;
    int diag_dumps = 0;
};

Shared & shared();

// 过滤器在会话里留下的状态（原 _G.ai_rerank_state）
struct RerankState {
    std::string last;
    std::optional<std::string> skip;
    struct Top { std::string input, text; bool full = false, by_model = false; };
    std::optional<Top> top, prev;
    bool by_model = false;     // 本键的首选由模型参与选出（见 stick_anchor.h）
    // 本次输入各候选的模型分（重排时算的，与混输词图同一模型、同一上文），小写混输拿中文首选的分当基线
    std::string score_input;
    std::unordered_map<std::string, double> scores;
    std::string no_ctx_input;   // 这次输入因上文不足没有打分（小写混输据此判断基线是否可信）
};

// 一个 Rime 会话（输入框）的状态，由同一会话的处理器、上文接入层与过滤器共用
// 会话历史的可信度。Valid：全部来自上屏；Estimated：开头带着按退格推算出的残留文字；
// Dirty：遇到无法推算的编辑，已作废，下次上屏前没有会话历史；Empty：还没有会话历史
enum class CtxTrust { Empty, Valid, Estimated, Dirty };

struct SessionState {
    // 处理器：本会话上屏词序列与上文基座
    std::vector<std::string> history, prev_hist;
    std::vector<CommitRecord> commit_base;
    // history 开头的 hist_carried 条是退格推算后留下的文字（commit_base 之前的部分）。
    // 它与之后的上屏同属一份会话历史，一起截断、一起作废，不单独作为上文来源
    size_t hist_carried = 0;
    CtxTrust hist_trust = CtxTrust::Empty;
    // 光标位置已知：上一次上屏之后没有点击、导航或无法推算的编辑。只有已知时才推算退格
    bool caret_known = false;
    int est_deletes = 0;   // 上一次上屏之后连续推算的删除次数，超过上限按无法推算处理
    std::string last_prep_ctx;
    // 上文接入层（ai_rerank_app_ctx）
    bool app_ctx = false;
    bool history_mode = false;
    std::optional<std::string> app_last_prep;
    int64_t app_last_prep_t = 0;
    // 过滤器
    std::optional<RerankState> rerank;
    std::shared_ptr<SelectInfo> select_info;
    RankHints rank_hints;
    std::optional<bool> refresh_opt;
    bool in_filter = false;
    // 纠错结果按（上文, 输入）缓存，翻页和重绘不重算
    unsigned typo_generation = 0;
    std::string typo_key;
    std::optional<TypoOutcome> typo_val;
    // 造词工坊：本会话最近一次已上屏变体的语义还原（仅供紧接的下一段模型上文使用，不持久化）
    struct FormulaContextMap {
        std::string surface;
        std::string semantic;
        bool active = false;
        const SessionHost * owner = nullptr;
        std::string map(const SessionHost & host, const std::string & text) {
            if (!active || owner != &host) return text;
            if (host.get_option("ai_no_log")) {
                clear();
                return text;
            }
            auto mapped = apply_formula_context(text, surface, semantic, true);
            if (!text.empty() && mapped == text) clear();  // 已观察到不一致，不允许同文跳转后重新命中
            return mapped;
        }
        void clear() {
            surface.clear();
            semantic.clear();
            active = false;
            owner = nullptr;
        }
    } formula_ctx;
};

}  // namespace suzu::logic
