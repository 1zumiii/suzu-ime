// 移植自 suzu/rime-suzu lua/emoji_defer_filter.lua 与 emoji_custom.lua（GPL-3.0）
// emoji 候选推迟到第二页（page_size 之后），并为 116 段默认文本样式的单码位 emoji 补 U+FE0F。
// 同时支持用户目录 emoji_custom.txt 自定义映射（拼音键跟在首位后、词键跟在对应词后，去重不计 U+FE0F）。
// 派生候选（Origin::Derived）：此过滤器本身就作用于 simplifier@emoji 产出的 simplified 派生候选。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_emoji_defer_filter();

}  // namespace suzu::addons
