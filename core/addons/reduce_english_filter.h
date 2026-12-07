// 移植自 rime-ice lua/reduce_english_filter.lua（GPL-3.0）
// 降低部分英语单词在候选项中的位置：非命中编码 active() 直接返回 false 零开销跳过。
// 惰性有界：cap() = 32，放行前 idx-1 个非降权候选或暂存达上限即 flush 并进入透传。
// 派生候选（Origin::Derived）：按 cand.text 是否含英文字母判断（emoji/汉字派生均不含英文字母，直接放行）。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_reduce_english_filter(std::string_view ns = "reduce_english_filter");

}  // namespace suzu::addons
