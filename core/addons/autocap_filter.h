// 移植自 rime-ice lua/autocap_filter.lua（GPL-3.0）
// 英文自动大写：纯流式，cap() = 0，小写/单字输入 active() 直接返回 false 零开销跳过。
// 派生候选（Origin::Derived）：直接透传，不改写。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_autocap_filter();

}  // namespace suzu::addons
