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

// 夹着英文的整句按模型分胜过了中文首选：AI 标移到它上面
void badge_latin(std::vector<Cand> & cands, const std::string & badge);

// 2～12 个字母、像拼音的输入（候选异常诊断用）
bool short_pinyin(const std::string & input);

}  // namespace suzu::logic
