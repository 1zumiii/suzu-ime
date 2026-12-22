// 最近使用优先（原 recent_boost_filter.lua）。
// 使用记录在用户目录的 recent_words.tsv（每行：时间戳<Tab>词），每个会话各自读取一次。
// 统一排序时本模块不改顺序，只给排序点提供“最近用过”与提升前的原名次（RankHints）。
// 方案没有写 llm_rerank/ranker: unified 时（现有方案都没写），按旧规则把最近用过或有个人词对的词提升到第 idx 位；
// 只提升覆盖整段输入的候选，idx 不小于 2（read_recent_config 负责）。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "logic/candidate.h"

namespace suzu::logic {

class PersonalPairs;

struct RecentConfig {
    int64_t window_sec = 72 * 3600;
    int idx = 2;
    int max_boost = 2;
    int scan = 40;
    int min_count = 1;
    int max_records = 3000;
    bool pairs = true;
    double min_pair = 1.5;
    bool unified = false;   // llm_rerank/ranker == "unified"
};

// 给 AI 过滤器的提示：提升之前的原名次、窗口内用过的词
struct RankHints {
    std::string input;
    std::unordered_map<std::string, int> ro;   // 词 → 提升前名次（1 起，同词取第一次出现）
    std::unordered_map<std::string, int> rec;  // 词 → 1
    bool valid = false;
};

struct PersonalSwitches {
    bool recent_off = false, pairs_off = false, corr_off = false;
};

class RecentWords {
public:
    // path 为 recent_words.tsv 的完整路径；读记录并在超量时归档截断
    void init(const std::string & path, const RecentConfig & cfg, PersonalPairs * pp);

    // 运行时热更新配置；若时间窗口变大则重读记录以补全窗口内词条
    void update_config(const RecentConfig & cfg);

    // 上屏通知（只处理可记录的类型）。pairs_off/recent_off 来自运行时选项 suzu_pairs_off/suzu_recent_off
    // 受限输入框（ai_no_log）连下一次学习用的前词也不能留下。
    void on_commit(const CommitRecord & rec, bool pairs_off, bool recent_off, bool no_log = false);

    // 撤回最近一次上屏记的“最近用过”（选词后立刻退格时调用）：只撤回词等于 word、记下不超过 max_age 秒的那条；
    // 内存里恢复成记之前的值，recent_words.tsv 里删掉那一行。词对与选择由 PersonalPairs::undo_last 撤回
    void undo_last(const std::string & word, int64_t max_age = 3, std::optional<int64_t> now = std::nullopt);

    // 又有新的上屏，它的记录要等回执：先前那次的记录从此不再可撤回
    void seal();

    // 过滤：buf 为前 scan 个候选（调用方只取这么多），code 为 ctx.input。
    // 输入不是普通拼音时返回 false（调用方原样输出，不更新提示）。
    // 否则填 hints，并在 order 里给出 buf 的输出顺序（统一排序时为原顺序）
    bool filter(const std::string & code, const std::vector<Cand> & buf, const PersonalSwitches & sw,
                RankHints & hints, std::vector<int> & order) const;

    const RecentConfig & config() const { return cfg_; }
    static bool eligible(const std::string & type);

private:
    struct Word { int64_t last = 0; int count = 0; };
    struct Undo { std::string text, line; std::optional<Word> before; int64_t ts = 0; };
    RecentConfig cfg_;
    PersonalPairs * pp_ = nullptr;
    std::string path_;
    std::unordered_map<std::string, Word> words_;
    std::optional<Undo> undo_;
};

}  // namespace suzu::logic
