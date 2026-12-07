// 移植自 rime-ice lua/lunar.lua（GPL-3.0）
// 公历转农历与今日农历查询：accepts() O(1)，模板预解析零正则。
// 数据查询走 SessionHost::reverse_lookup("lunar", YYYYMMDD)（回落 "lua/lunar.db"），支持注入时钟测试。
#pragma once
#include <ctime>
#include <functional>
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_lunar_translator(
    std::string_view ns = "lunar",
    std::function<std::time_t()> now_fn = nullptr);

}  // namespace suzu::addons
