#include "scene_pager.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {

namespace {

struct Pager {
  RectF arrows{}, panel{}, row{};  // row 是箭头左边最近的候选
  float inset = 0.0f;              // 候选离面板左边多远
};

// 没有箭头，或箭头不在候选行里时返回 false
bool FindPager(const DisplayList& list, Pager& p) {
  p.inset = 1e9f;
  for (const DrawCommand& c : list.commands) {
    if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kPager) {
      p.arrows = p.arrows.Empty() ? c.rect : RectF{std::min(p.arrows.left, c.rect.left), std::min(p.arrows.top, c.rect.top), std::max(p.arrows.right, c.rect.right), std::max(p.arrows.bottom, c.rect.bottom)};
    }
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kPanelFill) p.panel = c.rect;
  }
  if (p.arrows.Empty() || p.panel.Empty()) return false;
  const float mid = (p.arrows.top + p.arrows.bottom) * 0.5f;
  for (const DrawCommand& c : list.commands) {
    if (c.kind != DrawOpKind::kFillRoundedRect || c.layer != RenderLayer::kHighlight) continue;
    p.inset = std::min(p.inset, c.rect.left - p.panel.left);
    if (c.rect.top > mid || c.rect.bottom < mid || c.rect.right > p.arrows.left) continue;
    if (p.row.Empty() || c.rect.right >= p.row.right) p.row = c.rect;
  }
  return !p.row.Empty();
}

}  // namespace

// 与同一行的候选一样高，两边留同样的空
bool PagerCard(const DisplayList& list, float s, RectF& out) {
  Pager p;
  if (!FindPager(list, p)) return false;
  out = RectF{std::max(p.row.right + 3.0f * s, p.arrows.left - 9.0f * s), p.row.top, std::max(p.arrows.right + 2.0f * s, std::min(p.panel.right - p.inset, p.arrows.right + 9.0f * s)), p.row.bottom};
  return out.right > out.left;
}

BaseFrame BaseBars(const DisplayList& list, float s, const std::array<float, 4>& sides, float grow, bool hold_pager) {
  const auto it = std::find_if(list.commands.begin(), list.commands.end(), [](const DrawCommand& c) { return c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kPanelFill; });
  if (it == list.commands.end()) return {};
  const RectF& r = it->rect;
  // 每条边分成候选框外面和里面两截。里面的一截在太矮的候选框里跟着变薄，免得盖住候选
  auto outer = [&](size_t i) { return std::round(sides[i] * s * grow); };
  auto inner = [&](size_t i) { return std::round(std::min(sides[i] * s * (1.0f - grow), r.Height() * 0.25f)); };
  const RectF o{r.left - outer(3), r.top - outer(0), r.right + outer(1), r.bottom + outer(2)};
  RectF in{r.left + inner(3), r.top + inner(0), r.right - inner(1), r.bottom - inner(2)};
  const float top = in.top - o.top, right = o.right - in.right, bottom = o.bottom - in.bottom, left = in.left - o.left;
  BaseFrame frame;
  frame.outer = o;
  frame.corner = std::min(it->radius, std::max({top, right, bottom, left}) * 0.5f);
  const int count = (top > 0.0f) + (right > 0.0f) + (bottom > 0.0f) + (left > 0.0f);
  frame.width = count > 0 ? (top + right + bottom + left) / static_cast<float>(count) : 0.0f;
  std::vector<RectF>& out = frame.bars;
  if (top > 0.0f) out.push_back(RectF{o.left, o.top, o.right, in.top});
  if (bottom > 0.0f) out.push_back(RectF{o.left, in.bottom, o.right, o.bottom});
  if (left > 0.0f) out.push_back(RectF{o.left, o.top, in.left, o.bottom});
  if (Pager p; hold_pager && right > 0.0f && FindPager(list, p)) frame.block = true, in.right = std::min(in.right, std::round(std::max(p.row.right, p.arrows.left - 9.0f * s)));
  if (right > 0.0f) out.push_back(RectF{in.right, o.top, o.right, o.bottom});
  frame.inner = in;
  return frame;
}

}  // namespace suzu::render
