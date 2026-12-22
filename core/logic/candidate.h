// 业务层用的候选与上屏记录：只有数据，不依赖 librime。适配层负责与 rime::Candidate 互转。
#pragma once
#include <cstddef>
#include <string>

namespace suzu::logic {

struct Cand {
    std::string text;
    std::string type;       // phrase、user_phrase、sentence、completion……
    std::string comment;
    std::string preedit;
    size_t start = 0, end = 0;
    double quality = 0;
    int src = -1;           // 适配层用：原候选的编号；业务层新造的候选为 -1
    bool shadow = false;    // 原候选换了注释（ShadowCandidate）：src 有效，comment 为新注释
    bool pinned = false;    // 置顶候选（pin_cand_filter 按用户配置提到最前的词及其派生候选）：AI 重排不动它们
    int not_before = 0;     // 降频候选（cold_word_drop）：排完后前面至少留这么多个别的候选，0 为没有降频
};

struct CommitRecord {
    std::string text;
    std::string type;
};

}  // namespace suzu::logic
