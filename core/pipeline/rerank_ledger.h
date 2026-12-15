// 候选会话与 AI 重排之间的边界。
//
// 会话拥有候选在 Rime 菜单里的下标、来源（Rime、派生、工具、Suzu）与派生候选的原文字；
// AI 重排（logic::RerankFilter）只看到按拉取顺序编号的候选（Cand::src 为拉取序号），负责次序与门控。
// 一次重排：record() 逐个记下拉给重排的候选，resolve() 把重排的结果换回带下标与来源的条目。
#pragma once
#include <string>
#include <vector>

#include "logic/candidate.h"
#include "pipeline/stage.h"

namespace suzu::pipeline {

// 会话候选列表里的一项。cand.src 与 menu_index 相同
struct Entry {
    logic::Cand cand;
    int menu_index = -1;   // 在 Rime 菜单里的下标；Suzu 生成的候选为 -1
    Origin origin = Origin::Rime;
    std::string genuine;   // 派生候选（emoji、简繁）的原文字；造词工坊条目绝不把原词放进这里
    std::string formula_semantic;  // 仅造词工坊命中且需下一段语义还原时非空
    std::string formula_rule_id;   // 仅造词工坊命中条目非空
};

class RerankLedger {
public:
    void clear() { pulled_.clear(); }
    size_t size() const { return pulled_.size(); }

    // 记下拉给重排的候选（it.cand.src 为 Rime 菜单下标），返回交给重排的副本：src 换成拉取序号
    logic::Cand record(Item && it);

    // 重排的结果换回条目。src 落在拉取序号内的取回记下的候选（换了注释的用新注释）；
    // 其余是重排生成的候选，记为 Suzu 的候选，菜单下标为 -1
    std::vector<Entry> resolve(const std::vector<logic::Cand> & head) const;

    // 重排出错：已拉的候选按拉取顺序原样输出
    const std::vector<Entry> & passthrough() const { return pulled_; }

private:
    std::vector<Entry> pulled_;
};

}  // namespace suzu::pipeline
