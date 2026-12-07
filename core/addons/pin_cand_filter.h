// 移植自 rime-ice lua/pin_cand_filter.lua（GPL-3.0）
// 置顶候选项：支持空格自动生成简码（含 zh/ch/sh）、显式简码优先、" > " 分隔符。
// 惰性有界：最多缓冲 cap()=100 个非置顶候选，找齐或遇到无规则段或满上限即 flush 并进入透传。
// 派生候选（Origin::Derived）：按 base_text() 归入原候选所在置顶槽位，跟随原候选一起置顶，不单独计数。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_pin_cand_filter(std::string_view ns = "pin_cand_filter");

}  // namespace suzu::addons
