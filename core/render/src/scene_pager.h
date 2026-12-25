#pragma once

#include <array>
#include <vector>

#include "suzu/render/display_list.h"

namespace suzu::render {

// 翻页箭头那张卡片的位置。没有箭头，或箭头不在候选行里时返回 false
bool PagerCard(const DisplayList& list, float s, RectF& out);

// 实体边框的各条，sides 是上、右、下、左的粗细。左右两条压在上下两条的端头上。
// hold_pager 时右边那条宽到把候选行里的翻页箭头包进去
struct BaseFrame {
  std::vector<RectF> bars;
  RectF outer{};          // 四条边的外沿
  float corner = 0.0f;    // 每条边自己的圆角
  RectF inner{};          // 四条边围出来的空当
  float width = 0.0f;     // 斜边的厚度，取各边的平均
  bool block = false;     // 右边包住了箭头，是一整块
};
BaseFrame BaseBars(const DisplayList& list, float s, const std::array<float, 4>& sides, float grow, bool hold_pager);

}  // namespace suzu::render
