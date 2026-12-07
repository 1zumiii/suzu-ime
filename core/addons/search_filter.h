// 部件拆字辅码过滤（原 rime-radical-pinyin search.lua）：
// 输入中带辅码引导符（默认 `）时，按指定方案词典或反查库筛出符合辅码的候选。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_search_filter(std::string_view ns = "radical_pinyin");

}  // namespace suzu::addons
