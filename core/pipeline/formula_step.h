// 造词工坊：在重排之后的列表里插入公式变体。支持独立词与句内（句首、句中、句末）完整公式片段、语义整句构句、
// 区间保护与去重；按全拼切分，双拼和九键下不做。规则的匹配与判定见 logic/formula_variants.h，这里保管一次组字期间的状态。
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/formula_variants.h"
#include "logic/host.h"
#include "logic/shared.h"
#include "pipeline/rerank_ledger.h"

namespace suzu::pipeline {

class FormulaStep {
public:
    struct Query {
        const std::string & raw, & compact;
        bool caret_at_end = true;
        bool partly_picked = false;           // 已经选定了前一段
        std::function<bool(const std::string & text, const std::string & code)> cold;   // 被用户隐藏的词；可以为空
    };
    void begin(logic::SessionHost & host);                              // 组字中的每次查询，在取候选之前
    void idle(logic::SessionHost & host, logic::SessionState & st);     // 组字结束
    void apply(std::vector<Entry> & list, const Query & q, logic::SessionHost & host, logic::SessionState & st, logic::AiBackend * ai);
    // 列表后面与已插入的变体重复的候选
    bool repeats(const logic::Cand & c) const { return !inserted_.empty() && c.text == inserted_ && c.start == 0 && c.end == inserted_end_; }
    // 上屏了一个候选（空：不是变体）：变体的语义记作下一段的上文
    void committed(const Entry * e, logic::SessionHost & host, logic::SessionState & st);
    uint64_t generation() const { return gen_; }   // 每次组字加一

private:
    std::shared_ptr<const logic::FormulaSnapshot> snap_;   // 组字期间固定一份规则，离开后再热更新
    logic::FormulaSpanHint span_;
    std::string inserted_;
    size_t inserted_end_ = 0;
    uint64_t gen_ = 0;
    std::unordered_set<std::string> submitted_;
    bool composing_ = false, committed_ = false;
};

}  // namespace suzu::pipeline
