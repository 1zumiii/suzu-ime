// 薄适配层：直接转发到跨端共享渲染核心 core/render（skin_geom / image_ops），消除 Windows 侧重复算法。
#include "skin_geometry.h"

#include "suzu/render/image_ops.h"
#include "suzu/render/skin_geom.h"

namespace suzu::win::tip::skin {
namespace {

::suzu::render::RectF ToCore(const RectF& r) noexcept {
  return ::suzu::render::RectF{r.left, r.top, r.right, r.bottom};
}

RectF FromCore(const ::suzu::render::RectF& r) noexcept {
  return RectF{r.left, r.top, r.right, r.bottom};
}

::suzu::render::FrameEdge ToCoreEdge(FrameEdge e) noexcept {
  return e == FrameEdge::kStretch ? ::suzu::render::FrameEdge::kStretch
                                  : ::suzu::render::FrameEdge::kTile;
}

}  // namespace

RectF Union(const RectF& a, const RectF& b) noexcept {
  return FromCore(::suzu::render::UnionRect(ToCore(a), ToCore(b)));
}

RectF Offset(const RectF& r, float dx, float dy) noexcept {
  return FromCore(::suzu::render::OffsetRect(ToCore(r), dx, dy));
}

bool BackgroundStrip(float box_w, float box_h, float img_w, float img_h, bool pixelated,
                     float align, bool repeat, bool scroll, Strip& out) noexcept {
  ::suzu::render::BackgroundStripLayout st{};
  if (!::suzu::render::ComputeBackgroundStrip(box_w, box_h, img_w, img_h, pixelated, align, repeat,
                                              scroll, st)) {
    return false;
  }
  out.tile_w = st.tile_w;
  out.tile_h = st.tile_h;
  out.first_x = st.first_x;
  out.y = st.y;
  out.count = st.count;
  return true;
}

RectF AspectRect(float box_w, float box_h, float img_w, float img_h, bool fill) noexcept {
  return FromCore(::suzu::render::ComputeAspectRect(box_w, box_h, img_w, img_h, fill));
}

float ScrollOffset(double elapsed_s, float speed_px, float tile_w) noexcept {
  return ::suzu::render::ComputeScrollOffset(elapsed_s, speed_px, tile_w);
}

std::vector<EdgeRun> FrameRuns(float span, float length, FrameEdge edge, bool pixelated) {
  const auto core_runs = ::suzu::render::ComputeFrameRuns(span, length, ToCoreEdge(edge), pixelated);
  std::vector<EdgeRun> out;
  out.reserve(core_runs.size());
  for (const auto& r : core_runs) out.push_back(EdgeRun{r.start, r.length});
  return out;
}

RectF FramePieceRect(FramePiece piece, float img_w, float img_h, const FramePart& part,
                     float box_w, float box_h, float scale) noexcept {
  ::suzu::render::FramePart cp{};
  cp.scale = part.scale;
  cp.x = part.x;
  cp.y = part.y;
  cp.edge = ToCoreEdge(part.edge);
  cp.pixelated = part.pixelated;
  return FromCore(::suzu::render::ComputeFramePieceRect(
      static_cast<::suzu::render::FramePiece>(static_cast<int>(piece)),
      img_w, img_h, cp, box_w, box_h, scale));
}

std::array<PixelRect, kFramePieceCount> SliceRects(int w, int h, int top, int right, int bottom,
                                                   int left) noexcept {
  const auto core = ::suzu::render::ComputeSliceRects(w, h, top, right, bottom, left);
  std::array<PixelRect, kFramePieceCount> out{};
  for (size_t i = 0; i < kFramePieceCount; ++i) {
    out[i] = PixelRect{core[i].x, core[i].y, core[i].w, core[i].h};
  }
  return out;
}

float WidgetWidth(int img_w, int img_h, float height_pt) noexcept {
  return ::suzu::render::ComputeWidgetWidth(img_w, img_h, height_pt);
}

RectF WidgetRect(float box_w, float widget_w, float widget_h, float anchor, float x,
                 float y) noexcept {
  return FromCore(::suzu::render::ComputeWidgetRect(box_w, widget_w, widget_h, anchor, x, y));
}

RectF ShadowExtent(const RectF& box, float radius, float spread, float offset_x,
                   float offset_y) noexcept {
  return FromCore(::suzu::render::ComputeShadowExtent(ToCore(box), radius, spread, offset_x, offset_y));
}

std::array<int, 3> BoxBlurRadii(float sigma) noexcept {
  return ::suzu::render::BoxBlurRadii(sigma);
}

std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, float corner, float sigma,
                                            int& pad) {
  return ::suzu::render::BlurredRoundedRectMask(shape_w, shape_h, corner, sigma, pad);
}

std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, const suzu::render::Corners& corners,
                                            float sigma, int& pad) {
  return ::suzu::render::BlurredRoundedRectMask(shape_w, shape_h, corners, sigma, pad);
}

int ShadowMaskSpan(int span, float corner, int pad) noexcept {
  return ::suzu::render::ShadowMaskSpan(span, corner, pad);
}

BadgeMetrics BadgeLayout(float em, float side_ratio, float row_top, float line_h, float dpi_scale,
                         float badge_scale, float offset_x, float offset_y,
                         float comment_gap) noexcept {
  const auto m = ::suzu::render::ComputeBadgeLayout(
      em, side_ratio, row_top, line_h, dpi_scale, badge_scale, offset_x, offset_y, comment_gap);
  return BadgeMetrics{m.side, m.gap, m.top, m.lead};
}

float BadgeScaleAt(float zoom, float font_size, float side_ratio, float badge_scale) noexcept {
  constexpr float kLeastShown = 10.0f;
  const float side = font_size * side_ratio * badge_scale;
  if (!(zoom > 0.0f) || !(side > 0.0f)) return badge_scale;
  return badge_scale * std::max(1.0f, std::min(side, kLeastShown) / (side * zoom));
}

size_t AnimationFrameAt(const std::vector<double>& delays, double elapsed_s,
                        double& next_s) noexcept {
  return ::suzu::render::ComputeAnimationFrameAt(delays, elapsed_s, next_s);
}

}  // namespace suzu::win::tip::skin
