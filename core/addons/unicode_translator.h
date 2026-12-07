// 移植自 rime-ice lua/unicode.lua（GPL-3.0）
// Unicode 码位输入（默认前缀 U + 至少 2 位十六进制）；accepts() O(1) 首字符检查。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_unicode_translator();

}  // namespace suzu::addons
