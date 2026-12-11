// 移植自 rime-ice lua/cold_word_drop/filter.lua 与 processor.lua（GPL-3.0）
// 冷词隐藏、降频、删除：
//   - Filter: 惰性有界，前 word_reduce_idx-1 个普通候选直接透传，期间遇到的降频词暂存，
//     前 idx-1 个放完后立即把暂存降频词输出，后续非隐藏/删除候选直接透传（零 180 缓冲）。
//   - 派生候选（Origin::Derived）：按 base_text()（原文字）判定，跟随原候选一起隐藏/删除/降频。
//   - 置顶（pin_cand，默认 Control+t）：高亮候选在当前输入码下固定为首选，再按一次取消；同一输入码可置顶多个，
//     最新的排最前。Filter 把置顶词提到最前并标 Cand::pinned，AI 重排不再挪动它们。只认原候选（不含派生候选）。
//   - 存储：用户目录 suzu/cold_word_drop.tsv；首次不存在时自动从 lua/cold_word_drop/*.lua 单向导入。
#pragma once
#include <memory>

#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_cold_word_drop_filter();
std::unique_ptr<pipeline::Processor> make_cold_word_drop_processor();

}  // namespace suzu::addons
