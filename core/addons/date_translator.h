// 移植自 rime-ice lua/date_translator.lua 与 convert_ar_num_to_zh.lua（GPL-3.0）
// 日期、时间、星期、ISO 8601、时间戳、中文日期、英文日期。
// accepts() O(1) 精确比对 7 个触发词，不匹配零分配。支持注入时钟用于确定性测试。
#pragma once
#include <ctime>
#include <functional>
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_date_translator(
    std::string_view ns = "date_translator",
    std::function<std::time_t()> now_fn = nullptr);

}  // namespace suzu::addons
