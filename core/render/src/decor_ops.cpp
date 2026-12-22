#include "decor_ops.h"

#include <cmath>

#include "suzu/render/skin_geom.h"

namespace suzu::render {

void EmitBackground(const Appearance& ap, const EffectiveLayer& layer, const RectF& panel, float radius, float s,
                    double elapsed_s, std::vector<DrawCommand>& out) {
  if (!ap.decorations_enabled || ap.background_asset_id == 0 || ap.background_img_w <= 0 || ap.background_img_h <= 0) return;
  const float ox = panel.left, oy = panel.top, panel_w = panel.Width(), panel_h = panel.Height();
  DrawCommand clip_in{};
  clip_in.kind = DrawOpKind::kPushRoundedClip;
  clip_in.layer = RenderLayer::kBackgroundArt;
  clip_in.rect = panel;
  clip_in.radius = radius;
  out.push_back(clip_in);

  if (ap.background_fit == SkinFit::kHeight) {
    BackgroundStripLayout st{};
    if (ComputeBackgroundStrip(panel_w, panel_h, static_cast<float>(ap.background_img_w),
                               static_cast<float>(ap.background_img_h), ap.background_pixelated,
                               ap.background_align, ap.background_repeat, ap.background_scroll, st)) {
      float shift = ap.background_scroll
                        ? ComputeScrollOffset(elapsed_s, ap.background_scroll_speed * s, st.tile_w)
                        : 0.0f;
      if (ap.background_pixelated) shift = std::round(shift);
      for (int i = 0; i < st.count; ++i) {
        const float x0 = std::round(ox + st.first_x - shift + st.tile_w * static_cast<float>(i));
        const float y0 = std::round(oy + st.y);
        DrawCommand tile{};
        tile.kind = DrawOpKind::kDrawBitmap;
        tile.layer = RenderLayer::kBackgroundArt;
        tile.blend = layer.blend;
        tile.opacity = layer.opacity;
        tile.rect = RectF{x0, y0, x0 + std::round(st.tile_w), y0 + std::round(st.tile_h)};
        tile.asset_id = ap.background_asset_id;
        tile.pixelated = ap.background_pixelated;
        out.push_back(tile);
      }
    }
  } else {
    const RectF ar = ComputeAspectRect(panel_w, panel_h, static_cast<float>(ap.background_img_w),
                                       static_cast<float>(ap.background_img_h),
                                       ap.background_fit == SkinFit::kFill);
    DrawCommand img{};
    img.kind = DrawOpKind::kDrawBitmap;
    img.layer = RenderLayer::kBackgroundArt;
    img.blend = layer.blend;
    img.opacity = layer.opacity;
    img.rect = RectF{std::round(ox + ar.left), std::round(oy + ar.top),
                     std::round(ox + ar.right), std::round(oy + ar.bottom)};
    img.asset_id = ap.background_asset_id;
    img.pixelated = ap.background_pixelated;
    out.push_back(img);
  }

  if (ap.background_mask_color.a > 0) {
    DrawCommand mask{};
    mask.kind = DrawOpKind::kFillRoundedRect;
    mask.layer = RenderLayer::kBackgroundArt;
    mask.blend = layer.blend;
    mask.opacity = layer.opacity;
    mask.rect = panel;
    mask.radius = 0.0f;
    mask.color = ap.background_mask_color;
    out.push_back(mask);
  }

  DrawCommand clip_out{};
  clip_out.kind = DrawOpKind::kPopClip;
  clip_out.layer = RenderLayer::kBackgroundArt;
  out.push_back(clip_out);
}

void EmitFrame(const Appearance& ap, const EffectiveLayer& layer, const RectF& panel, float s,
               std::vector<DrawCommand>& out) {
  if (!ap.decorations_enabled) return;
  const float ox = panel.left, oy = panel.top, panel_w = panel.Width(), panel_h = panel.Height();
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = 0; i < kFramePieceCount; ++i) {
      const FramePiece piece = static_cast<FramePiece>(i);
      const bool is_corner = (piece == FramePiece::kTopLeft || piece == FramePiece::kTopRight ||
                              piece == FramePiece::kBottomLeft || piece == FramePiece::kBottomRight);
      if (is_corner != (pass == 1)) continue;
      const FramePart& fp = ap.frame_parts[i];
      if (fp.asset_id == 0 || fp.img_w <= 0 || fp.img_h <= 0) continue;
      const RectF fr = OffsetRect(
          ComputeFramePieceRect(piece, static_cast<float>(fp.img_w), static_cast<float>(fp.img_h),
                                fp, panel_w, panel_h, s),
          ox, oy);
      if (is_corner) {
        DrawCommand fc{};
        fc.kind = DrawOpKind::kDrawBitmap;
        fc.layer = RenderLayer::kBorderFrame;
        fc.blend = layer.blend;
        fc.opacity = layer.opacity;
        fc.rect = RectF{std::round(fr.left), std::round(fr.top), std::round(fr.right), std::round(fr.bottom)};
        fc.asset_id = fp.asset_id;
        fc.pixelated = fp.pixelated;
        out.push_back(fc);
      } else {
        const bool horiz = (piece == FramePiece::kTop || piece == FramePiece::kBottom);
        const float span = horiz ? fr.Width() : fr.Height();
        const float seg_len = static_cast<float>(horiz ? fp.img_w : fp.img_h) * fp.scale * s;
        for (const EdgeRun& run : ComputeFrameRuns(span, seg_len, fp.edge, fp.pixelated)) {
          DrawCommand fe{};
          fe.kind = DrawOpKind::kDrawBitmap;
          fe.layer = RenderLayer::kBorderFrame;
          fe.blend = layer.blend;
          fe.opacity = layer.opacity;
          fe.rect = horiz
                        ? RectF{std::round(fr.left + run.start), std::round(fr.top),
                                std::round(fr.left + run.start + run.length), std::round(fr.bottom)}
                        : RectF{std::round(fr.left), std::round(fr.top + run.start),
                                std::round(fr.right), std::round(fr.top + run.start + run.length)};
          fe.asset_id = fp.asset_id;
          fe.pixelated = fp.pixelated;
          out.push_back(fe);
        }
      }
    }
  }
}

}  // namespace suzu::render
