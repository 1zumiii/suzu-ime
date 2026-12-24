#pragma once
// 把主题里“第几个候选、哪条缝”换算成网格上的位置

#include <vector>

#include "suzu/render/pixel_rig.h"

namespace suzu::render {

struct PixelJoint {
  int left = 0, right = 0;  // 两边的容器在 tubes 里的下标
  int row = 0;
  bool candidates = false;  // 两边都是候选
};
std::vector<PixelJoint> PixelJoints(const std::vector<PixelTube>& tubes);
int PixelRows(const std::vector<PixelTube>& tubes);
int PixelItems(const std::vector<PixelTube>& tubes);

// joint 为正在重复的那条缝，没有时为 -1
bool PlacePixel(const std::vector<PixelTube>& tubes, const PixelPoint& p, int row, int joint, float& x, float& y);
// 依次列出部件要画的每一份：回调的参数为行、缝
template <typename F>
void EachPixelPart(const std::vector<PixelTube>& tubes, const PixelPart& p, F&& draw) {
  const int rows = PixelRows(tubes), items = PixelItems(tubes);
  if (rows == 0 || items < p.min_items || items > p.max_items) return;
  if ((p.when == PixelPart::When::kRow && rows != 1) || (p.when == PixelPart::When::kColumn && rows == 1)) return;
  if (p.each == PixelPart::Each::kJoint) {
    const std::vector<PixelJoint> all = PixelJoints(tubes);
    for (size_t i = 0; i < all.size(); ++i) draw(all[i].row, static_cast<int>(i));
  } else {
    for (int r = 0; r < (p.each == PixelPart::Each::kRow ? rows : 1); ++r) draw(r, -1);
  }
}

}  // namespace suzu::render
