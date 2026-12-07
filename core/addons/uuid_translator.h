// 移植自 rime-ice lua/uuid.lua（GPL-3.0）
// 生成 RFC 4122 UUID v4；accepts() O(1) 精确比对触发词，不匹配零开销。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_uuid_translator(std::string_view ns = "uuid");

}  // namespace suzu::addons
