// 移植自 rime-ice lua/calc_translator.lua（GPL-3.0）
// 计算器：accepts() O(1) 前缀比对，内置安全递归下降表达式求值器（无需 Lua load/pcall）。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_calc_translator();

}  // namespace suzu::addons
