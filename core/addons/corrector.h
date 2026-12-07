// 移植自 rime-ice lua/corrector.lua（GPL-3.0）
// 错音错字提示：单次流式遍历，cap() = 0，静态排序表二分零分配查找。
// 派生候选（Origin::Derived）：按 base_text() 比对词条，使 simplifier 之后的派生候选也能正确处理注释。
#pragma once
#include <memory>
#include <string_view>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_corrector(std::string_view ns = "corrector");

}  // namespace suzu::addons
