// 移植自 suzu/rime-suzu lua/model_badge_filter.lua（GPL-3.0）
// 语法模型标记：整句（type == "sentence"）后追加 badge；gram 文件不存在时 active() 返回 false。
// 派生候选（Origin::Derived）：按 cand.type 判定（仅 sentence 追加）。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_model_badge_filter(std::string_view ns = "model_badge_filter");

}  // namespace suzu::addons
