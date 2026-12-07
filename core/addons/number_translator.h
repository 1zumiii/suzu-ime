// 移植自 rime-ice lua/number_translator.lua（GPL-3.0）
// 数字与金额大小写转换：accepts() O(1) 首字符检查，无正则。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_number_translator();

}  // namespace suzu::addons
