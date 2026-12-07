// 移植自 suzu/rime-suzu lua/cn_en_spacer.lua（GPL-3.0）
// 中英混输词条自动空格：纯流式，cap() = 0，零正则，纯中文/纯英文候选零分配直接透传。
// 派生候选（Origin::Derived）：按 cand.text 正常处理（若派生结果含中英混排同样补空格）。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_cn_en_spacer();

}  // namespace suzu::addons
