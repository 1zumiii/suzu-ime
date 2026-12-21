#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

RectF UnionRect(const RectF& a, const RectF& b) noexcept;
RectF OffsetRect(const RectF& r, float dx, float dy) noexcept;

struct BackgroundStripLayout {
  float tile_w = 0, tile_h = 0, first_x = 0, y = 0;
  int count = 0;
};

bool ComputeBackgroundStrip(float box_w, float box_h, float img_w, float img_h,
                            bool pixelated, float align, bool repeat, bool scroll,
                            BackgroundStripLayout& out) noexcept;

RectF ComputeAspectRect(float box_w, float box_h, float img_w, float img_h, bool fill) noexcept;
float ComputeScrollOffset(double elapsed_s, float speed_px, float tile_w) noexcept;

struct EdgeRun {
  float start = 0, length = 0;
};

std::vector<EdgeRun> ComputeFrameRuns(float span, float length, FrameEdge edge, bool pixelated);
RectF ComputeFramePieceRect(FramePiece piece, float img_w, float img_h, const FramePart& part,
                            float box_w, float box_h, float scale) noexcept;

std::array<PixelRect, kFramePieceCount> ComputeSliceRects(int w, int h, int top, int right,
                                                          int bottom, int left) noexcept;

float ComputeWidgetWidth(int img_w, int img_h, float height_px) noexcept;
RectF ComputeWidgetRect(float box_w, float widget_w, float widget_h,
                        float anchor, float x_px, float y_px) noexcept;

RectF ComputeShadowExtent(const RectF& box, float radius_px, float spread_px,
                          float offset_x_px, float offset_y_px) noexcept;

struct BadgeMetrics {
  float side = 0, gap = 0, top = 0, lead = 0;
};

BadgeMetrics ComputeBadgeLayout(float em, float side_ratio, float row_top, float line_h,
                                float dpi_scale, float badge_scale, float offset_x,
                                float offset_y, float comment_gap) noexcept;

size_t ComputeAnimationFrameAt(const std::vector<double>& delays, double elapsed_s,
                               double& next_s) noexcept;

}  // namespace suzu::render
