// 移植自 rime-ice lua/v_filter.lua（GPL-3.0）
// v 模式（2 字符且以 'v' 开头）单字符与特定符号优先；非 v 模式 active() 直接返回 false。
// 派生候选（Origin::Derived）：直接按 text 长度/特例判断（v 模式本就服务符号与单字符）。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_v_filter();

}  // namespace suzu::addons
