// 移植自 suzu/rime-suzu lua/digit_sep_cn.lua（GPL-3.0）
// 数字后暂存半角标点（, . :）接小写字母拼音时恢复中文标点。
// 注：原 Lua 依赖 Rime 首段 tag("punct_number") 与 engine:process_key 重放，
// 现有 ToolHost 尚未暴露这两项接口；本实现先以选项 "punct_number" 与 commit_text+set_input 实现等价逻辑，
// 宿主接口需求已在 ime-138 中提给 Mac-App。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Processor> make_digit_sep_cn();

}  // namespace suzu::addons
