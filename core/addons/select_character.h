// 移植自 rime-ice lua/select_character.lua（GPL-3.0）
// 以词定字：按首字/尾字快捷键将当前高亮候选的首字或尾字上屏，保留长句剩余部分。
// 注：当前 InputView 未提供 caret_pos，默认按光标位于输入末尾处理；若需支持光标在组合中间保留右侧输入，可由宿主在 InputView 补 caret_pos。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Processor> make_select_character();

}  // namespace suzu::addons
