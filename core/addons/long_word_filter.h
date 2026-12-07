// 移植自 rime-ice lua/long_word_filter.lua（GPL-3.0）
// 长词优先：将 count 个比首候选更长且不含字母数字的候选提升到第 idx 位。
// 惰性有界：cap() = 50，找齐 count 个或暂存满 50 个即 flush 并进入透传。
// 派生候选（Origin::Derived）：跟随上一个同 base_text() 的原候选去向，不单独提升、不单独计数。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_long_word_filter(std::string_view ns = "long_word_filter");

}  // namespace suzu::addons
