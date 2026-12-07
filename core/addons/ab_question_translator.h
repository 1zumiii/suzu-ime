// 正反问句翻译器（原 ab_question_translator.lua）：
// 按“X + 没/不 + X 开头的常用谓语词”生成正反问候选（如解没解决、优不优化）。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Translator> make_ab_question_translator();

}  // namespace suzu::addons
