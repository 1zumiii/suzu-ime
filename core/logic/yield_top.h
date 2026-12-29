// 排完之后的让位：首选总被改掉的，让常改选的词排到它前面（记录与判断见 yield_memory.h）
#pragma once
#include <string>
#include <vector>

#include "logic/candidate.h"
#include "logic/shared.h"

namespace suzu::logic {

struct Yielded {
    std::string raw_top;    // 引擎原来的首选，选词时按它记。首选是置顶的、不覆盖整段输入或功能关闭时为空
    bool moved = false;
};
Yielded yield_top(std::vector<Cand> & cands, const std::string & input, const std::string & badge, SessionState & st, bool on);

// 英文与中文首选用同一把尺子量过分之后：英文赢了，AI 标移到它上面；中文赢了，用过的英文词让出首位
void settle_latin(std::vector<Cand> & cands, const std::string & input, const std::string & badge, bool leads, bool yields);

// 2～12 个字母、像拼音的输入（候选异常诊断用）
bool short_pinyin(const std::string & input);

}  // namespace suzu::logic
