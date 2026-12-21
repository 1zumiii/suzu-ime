// 前缀稳定性：连续输入时，沿用上一键首选的开头（去掉末字），免得模型逐键改来改去。
// 只沿用模型参与选出的首选。没有模型时名次本身就稳定，而沿用加的分（unified/stick）远大于名次项，
// 会把编码没打完时的临时首选一直留到最后。模型偶尔一键超时，仍沿用它之前选出的开头。
#pragma once
#include <optional>
#include <string>
#include <utility>

#include "logic/shared.h"
#include "logic/utf8.h"

namespace suzu::logic {

// 返回要沿用的开头与上一键的首选；lam 为本键的模型权重。顺带记下本键的首选是否算模型选出的
inline std::optional<std::pair<std::string, std::string>> stick_anchor(RerankState & rs, const std::string & input, double lam) {
    const auto & prev = rs.top && rs.top->input == input ? rs.prev : rs.top;
    rs.by_model = lam > 0;
    if (!prev || !prev->full || !(lam > 0 || prev->by_model) || input.size() <= prev->input.size() ||
        input.compare(0, prev->input.size(), prev->input) != 0)
        return std::nullopt;
    rs.by_model = true;
    const auto ch = utf8_chars(prev->text);
    if (ch.size() < 3) return std::nullopt;
    std::string anchor;
    for (size_t i = 0; i + 1 < ch.size(); i++) anchor += ch[i];
    return std::make_pair(anchor, prev->text);
}

}  // namespace suzu::logic
