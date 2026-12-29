// 英文词与拼音词一起排序。模型不认识英文，用它的中文意思代打；但意思通顺不等于会在这里打英文
// （“我是”通顺，“我 yes”没人写），所以再加上常用程度：这个英文词与这个意思在中文文字里的频率之比。
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/rank_unified.h"

namespace suzu::logic {

// 与 llm->score 给中文词的分数同一口径。意思有多个时取最高的；没收录意思时为 p.lu；没打成分时为空
std::optional<double> latin_word_score(AiBackend & llm, const std::string & context, const std::string & word, const UnifiedParams & p);

// 首位门控只管中文之间：先不看英文词套用门控，再把它们放回原来的名次。latin[i] 为第 i 个候选是不是英文词
// base 为不用模型时的首位。返回是否动过
bool gate_beside_latin(std::vector<int> & order, const std::vector<int> & base_order, const std::vector<bool> & latin,
                       const std::vector<Feat> & feats, const UnifiedParams & p, double lam, double gate, GateTrace * trace = nullptr);

}  // namespace suzu::logic
