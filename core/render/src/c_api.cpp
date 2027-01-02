#include "suzu/render/c_api.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/image_ops.h"
#include "suzu/render/scene.h"
#include "suzu/render/scene_theme.h"
#include "suzu/render/text_style.h"
#include "suzu/render/pixel_text.h"
#include "scene_internal.h"
#include "scene_refract.h"

struct SuzuRenderSession {
  suzu::render::RenderSession core;
  std::vector<SuzuRenderCommand> c_commands;
  std::vector<SuzuRenderRectF> c_cells;
};

struct SuzuRenderScene {
  suzu::render::SceneTheme theme;
};

struct SuzuRenderList {
  suzu::render::DisplayList list;
};

struct SuzuRenderSceneCanvas {
  suzu::render::SceneRenderer renderer;
  suzu::render::SceneFrame frame;
  suzu::render::SceneMotionState motion;
  std::vector<uint8_t> pixels;
  bool backdrop = false;
  bool reduced_motion = false;
  suzu::render::RectF view{};  // 下一次只重画的一块，见 suzu_render_scene_canvas_set_view
};

struct SuzuRenderBytes {
  std::vector<uint8_t>* data;
};

namespace {

SuzuRenderRgba FromRgba(suzu::render::Rgba c) noexcept {
  return SuzuRenderRgba{c.r, c.g, c.b, c.a};
}

SuzuRenderRectF FromRect(const suzu::render::RectF& r) noexcept {
  return SuzuRenderRectF{r.left, r.top, r.right, r.bottom};
}

void CopyError(const std::string& error, char* out, size_t capacity) noexcept {
  if (out == nullptr || capacity == 0) return;
  const size_t n = std::min(error.size(), capacity - 1);
  std::memcpy(out, error.data(), n);
  out[n] = '\0';
}

// 只写调用方的结构体放得下的部分，struct_size 保持调用方填的值
template <class T>
int WriteOut(T value, T* out) noexcept {
  if (out == nullptr || out->struct_size < sizeof(uint32_t)) return 0;
  value.struct_size = out->struct_size;
  std::memcpy(out, &value, std::min<size_t>(out->struct_size, sizeof(T)));
  return 1;
}

suzu::render::Rgba ToRgba(SuzuRenderRgba c) noexcept {
  return suzu::render::Rgba{c.r, c.g, c.b, c.a};
}

suzu::render::ShadowStyle ToShadow(const SuzuRenderShadowStyle& s) noexcept {
  return suzu::render::ShadowStyle{
      s.radius_pt, s.spread_pt, s.offset_x_pt, s.offset_y_pt, ToRgba(s.color)};
}

uint32_t Packed(SuzuRenderRgba c) noexcept {
  return static_cast<uint32_t>(c.r) << 24 | static_cast<uint32_t>(c.g) << 16 | static_cast<uint32_t>(c.b) << 8 | c.a;
}

suzu::render::ColorRamp ToRamp(const SuzuRenderRamp& r) noexcept {
  suzu::render::ColorRamp out;
  if (r.count < 2 || r.count > 4) return out;
  out.count = r.count;
  for (size_t i = 0; i < static_cast<size_t>(r.count); ++i) out.color[i] = ToRgba(r.colors[i]), out.at[i] = r.stops[i];
  return out;
}

suzu::render::TextStyle ToTextStyle(const SuzuRenderTextStyle& s) noexcept {
  suzu::render::TextStyle out;
  out.fill.kind = static_cast<suzu::render::TextPaint>(std::min<uint8_t>(s.fill, 3));
  out.fill.ramp = ToRamp(s.fill_ramp);
  out.fill.angle = s.fill_angle;
  out.edge = {s.edge_color.a > 0, Packed(s.edge_color), s.edge_width, static_cast<suzu::render::EdgeSide>(std::min<uint8_t>(s.edge_side, 2)),
              ToRamp(s.edge_ramp), s.edge_angle};
  const auto shadow = [](const SuzuRenderTextShadow& w) { return suzu::render::TextShadow{w.color.a > 0, Packed(w.color), w.x, w.y, w.blur}; };
  const auto glow = [](const SuzuRenderTextGlow& g) { return suzu::render::TextGlow{g.color.a > 0, Packed(g.color), g.size, g.strength}; };
  out.shadow = shadow(s.shadow), out.inner_shadow = shadow(s.inner_shadow);
  out.glow = glow(s.glow), out.inner_glow = glow(s.inner_glow);
  out.blur = s.blur;
  return out;
}

}  // namespace

extern "C" {

uint32_t suzu_render_abi_version(void) {
  return SUZU_RENDER_ABI_VERSION;
}

void suzu_render_default_config(SuzuRenderBuildConfig* out_config) {
  if (!out_config) return;
  std::memset(out_config, 0, sizeof(*out_config));
  out_config->struct_size = sizeof(SuzuRenderBuildConfig);
  out_config->abi_version = SUZU_RENDER_ABI_VERSION;
  out_config->show_comment = 1;
  out_config->show_comment_text = 1;
  out_config->show_model_badge = 1;
  out_config->show_pager = 1;
  out_config->shadow_mode = 1;
  out_config->font_size_pt = 16.0f;
  out_config->label_font_size_pt = 14.0f;
  out_config->corner_radius_pt = 10.0f;
  out_config->border_width_pt = 1.0f;
  out_config->dpi_scale = 1.0f;
  out_config->is_last_page = 1;
  out_config->bg_color = SuzuRenderRgba{250, 248, 244, 255};
  out_config->border_color = SuzuRenderRgba{214, 211, 204, 255};
  out_config->text_color = SuzuRenderRgba{28, 30, 36, 255};
  out_config->hl_bg_color = SuzuRenderRgba{92, 133, 214, 255};
  out_config->hl_fg_color = SuzuRenderRgba{255, 255, 255, 255};
  out_config->widget_height_pt = 48.0f;
  out_config->widget_anchor = 1.0f;
  out_config->widget_y_pt = -6.0f;

  // v1.1 默认值
  out_config->font_weight = 400;
  out_config->label_weight = 400;
  out_config->highlight_weight = 400;
  out_config->padding_x_pt = 12.0f;
  out_config->padding_y_pt = 8.0f;
  out_config->item_gap_pt = 12.0f;
  out_config->row_gap_pt = 6.0f;
  out_config->item_padding_x_pt = 12.0f;
  out_config->item_height_pt = 0.0f;
  out_config->label_gap_pt = 4.0f;
  out_config->min_width_pt = 0.0f;
  out_config->max_width_pt = 0.0f;
  out_config->show_ai_badge = 1;
  out_config->vertical_pager_inline = 0;
  out_config->highlight_shadow = 0;
  out_config->decorations_enabled = 1;
  out_config->badge_scale = 1.0f;
  out_config->preedit_color = SuzuRenderRgba{68, 74, 86, 255};
  out_config->label_color = SuzuRenderRgba{110, 128, 172, 255};
  out_config->comment_color = SuzuRenderRgba{124, 132, 148, 255};
  out_config->marker_color = SuzuRenderRgba{110, 128, 172, 255};
  out_config->badge_color = SuzuRenderRgba{110, 128, 172, 255};
  out_config->shadow = SuzuRenderShadowStyle{10.0f, 0.0f, 0.0f, 4.0f, SuzuRenderRgba{0, 0, 0, 48}};
  out_config->hl_shadow = SuzuRenderShadowStyle{3.0f, 0.0f, 0.0f, 1.0f, SuzuRenderRgba{0, 0, 0, 64}};
  out_config->background_align = 0.5f;

  // v1.2 默认值
  out_config->comment_gap_pt = 4.0f;
  out_config->secondary_opacity = 1.0f;
  out_config->preedit_padding_x_pt = -1.0f;
  out_config->pager_spacing_pt = 2.0f;
  out_config->padding_left_pt = -1.0f;
  out_config->padding_top_pt = -1.0f;
  out_config->padding_right_pt = -1.0f;
  out_config->padding_bottom_pt = -1.0f;
  out_config->item_padding_left_pt = -1.0f;
  out_config->item_padding_right_pt = -1.0f;
  out_config->line_gap_pt = -1.0f;
  out_config->hl_corner_radius_pt = -1.0f;
  std::fill_n(out_config->corners_pt, 4, -1.0f);
  std::fill_n(out_config->hl_corners_pt, 4, -1.0f);
  out_config->show_highlight = 1;
}

SuzuRenderSession* suzu_render_session_create(void) {
  try {
    return new (std::nothrow) SuzuRenderSession();
  } catch (...) {
    return nullptr;
  }
}

void suzu_render_session_destroy(SuzuRenderSession* session) {
  try {
    delete session;
  } catch (...) {
  }
}

int suzu_render_build(SuzuRenderSession* session,
                      const SuzuRenderBuildConfig* config,
                      const char* preedit,
                      const SuzuRenderCandidate* candidates,
                      size_t candidate_count,
                      int32_t highlighted,
                      SuzuRenderMeasureFn measure_fn,
                      void* measure_user_data,
                      SuzuRenderFrameView* out_view) {
  try {
    if (!session || !config || !out_view) return 0;
    // 前向兼容校验：允许 v1 最小前缀或未来追加的新字段，但拒绝版本不匹配或过小结构体
    if (config->abi_version != SUZU_RENDER_ABI_VERSION ||
        config->struct_size < SUZU_RENDER_BUILD_CONFIG_V1_MIN_SIZE) {
      return 0;
    }

    SuzuRenderBuildConfig eff{};
    suzu_render_default_config(&eff);
    const size_t copy_bytes =
        std::min<size_t>(static_cast<size_t>(config->struct_size), sizeof(SuzuRenderBuildConfig));
    std::memcpy(&eff, config, copy_bytes);

    suzu::render::CandidateSnapshot snap;
    if (preedit) snap.preedit = preedit;
    if (eff.ai_badge_utf8) snap.ai_badge = eff.ai_badge_utf8;
    snap.highlighted = highlighted;
    snap.page_no = eff.page_no;
    snap.is_last_page = eff.is_last_page != 0;
    snap.elapsed_s = eff.elapsed_s;
    snap.candidates.reserve(candidate_count);
    for (size_t i = 0; i < candidate_count; ++i) {
      suzu::render::CandidateItem item;
      if (candidates && candidates[i].label) item.label = candidates[i].label;
      if (candidates && candidates[i].text) item.text = candidates[i].text;
      if (candidates && candidates[i].comment) item.comment = candidates[i].comment;
      snap.candidates.push_back(std::move(item));
    }

    suzu::render::Appearance ap;
    ap.orientation = eff.vertical ? suzu::render::LayoutOrientation::kVertical
                                  : suzu::render::LayoutOrientation::kHorizontal;
    ap.show_preedit = eff.show_preedit != 0;
    ap.show_comment = eff.show_comment != 0;
    ap.show_comment_text = eff.show_comment_text != 0;
    ap.show_model_badge = eff.show_model_badge != 0;
    ap.show_ai_badge = eff.show_ai_badge != 0;
    ap.show_pager = eff.show_pager != 0;
    ap.vertical_pager_inline = eff.vertical_pager_inline != 0;
    if (eff.pager_prev_utf8 && eff.pager_prev_utf8[0] != '\0') ap.pager_prev = eff.pager_prev_utf8;
    if (eff.pager_next_utf8 && eff.pager_next_utf8[0] != '\0') ap.pager_next = eff.pager_next_utf8;

    if (eff.font_size_pt > 0.0f) ap.font_size = eff.font_size_pt;
    if (eff.label_font_size_pt > 0.0f) ap.label_font_size = eff.label_font_size_pt;
    if (eff.font_weight > 0) ap.font_weight = eff.font_weight;
    if (eff.label_weight > 0) ap.label_weight = eff.label_weight;
    if (eff.highlight_weight > 0) ap.highlight_weight = eff.highlight_weight;
    ap.corner_radius = eff.corner_radius_pt;
    ap.border_width = eff.border_width_pt;
    ap.padding_x = eff.padding_x_pt;
    ap.padding_y = eff.padding_y_pt;
    ap.item_gap = eff.item_gap_pt;
    ap.row_gap = eff.row_gap_pt;
    ap.item_padding_x = eff.item_padding_x_pt;
    ap.item_height = eff.item_height_pt;
    ap.label_gap = eff.label_gap_pt;
    ap.min_width = eff.min_width_pt;
    ap.max_width = eff.max_width_pt;
    if (eff.badge_scale > 0.0f) ap.badge_scale = eff.badge_scale;
    ap.badge_offset_x = eff.badge_offset_x_pt;
    ap.badge_offset_y = eff.badge_offset_y_pt;

    ap.shadow_mode = static_cast<suzu::render::ShadowMode>(eff.shadow_mode);
    ap.shadow = ToShadow(eff.shadow);
    ap.highlight_shadow = eff.highlight_shadow != 0;
    ap.hl_shadow = ToShadow(eff.hl_shadow);

    ap.palette.bg = ToRgba(eff.bg_color);
    ap.palette.border = ToRgba(eff.border_color);
    ap.palette.text = ToRgba(eff.text_color);
    ap.palette.hl_bg = ToRgba(eff.hl_bg_color);
    ap.palette.hl_fg = ToRgba(eff.hl_fg_color);
    ap.palette.preedit = ToRgba(eff.preedit_color);
    ap.palette.label = ToRgba(eff.label_color);
    ap.palette.comment = ToRgba(eff.comment_color);
    ap.palette.marker = ToRgba(eff.marker_color);
    ap.palette.badge = ToRgba(eff.badge_color);

    ap.decorations_enabled = eff.decorations_enabled != 0;
    ap.background_asset_id = eff.background_asset_id;
    ap.background_img_w = eff.background_img_w;
    ap.background_img_h = eff.background_img_h;
    ap.background_fit = static_cast<suzu::render::SkinFit>(eff.background_fit);
    ap.background_align = eff.background_align;
    ap.background_repeat = eff.background_repeat != 0;
    ap.background_scroll = eff.background_scroll != 0;
    ap.background_scroll_speed = eff.background_scroll_speed_pt;
    ap.background_pixelated = eff.background_pixelated != 0;
    ap.background_mask_color = ToRgba(eff.background_mask_color);

    for (size_t i = 0; i < SUZU_RENDER_FRAME_PIECE_COUNT; ++i) {
      const SuzuRenderFramePart& src_fp = eff.frame_parts[i];
      suzu::render::FramePart& dst_fp = ap.frame_parts[i];
      dst_fp.asset_id = src_fp.asset_id;
      dst_fp.img_w = src_fp.img_w;
      dst_fp.img_h = src_fp.img_h;
      dst_fp.scale = src_fp.scale > 0.0f ? src_fp.scale : 1.0f;
      dst_fp.x = src_fp.x_pt;
      dst_fp.y = src_fp.y_pt;
      dst_fp.edge = static_cast<suzu::render::FrameEdge>(src_fp.edge);
      dst_fp.pixelated = src_fp.pixelated != 0;
    }

    ap.widget_asset_id = eff.widget_asset_id;
    ap.widget_img_w = eff.widget_img_w;
    ap.widget_img_h = eff.widget_img_h;
    ap.widget_height = eff.widget_height_pt;
    ap.widget_anchor = eff.widget_anchor;
    ap.widget_x = eff.widget_x_pt;
    ap.widget_y = eff.widget_y_pt;
    ap.widget_flipped = eff.widget_flipped != 0;
    ap.widget_pixelated = eff.widget_pixelated != 0;

    if (eff.label_suffix_utf8) ap.label_suffix = eff.label_suffix_utf8;
    ap.label_rise = eff.label_rise_pt;
    ap.comment_font_size = eff.comment_font_size_pt;
    ap.comment_gap = eff.comment_gap_pt;
    ap.secondary_opacity = eff.secondary_opacity;
    ap.preedit_height = eff.preedit_height_pt;
    ap.preedit_padding_x = eff.preedit_padding_x_pt;
    ap.min_height = eff.min_height_pt;
    ap.pager_cell_width = eff.pager_cell_width_pt;
    ap.pager_spacing = eff.pager_spacing_pt;
    ap.label_offset_x = eff.label_offset_x_pt;
    ap.label_offset_y = eff.label_offset_y_pt;
    ap.text_offset_x = eff.text_offset_x_pt;
    ap.text_offset_y = eff.text_offset_y_pt;
    ap.comment_offset_x = eff.comment_offset_x_pt;
    ap.comment_offset_y = eff.comment_offset_y_pt;
    ap.highlight_font_size = eff.highlight_font_size_pt;
    ap.padding_left = eff.padding_left_pt;
    ap.padding_top = eff.padding_top_pt;
    ap.padding_right = eff.padding_right_pt;
    ap.padding_bottom = eff.padding_bottom_pt;
    ap.item_padding_left = eff.item_padding_left_pt;
    ap.item_padding_right = eff.item_padding_right_pt;
    ap.line_gap = eff.line_gap_pt;
    ap.hl_corner_radius = eff.hl_corner_radius_pt;
    ap.hl_height = eff.hl_height_pt;
    std::copy_n(eff.corners_pt, 4, ap.corners.begin());
    std::copy_n(eff.hl_corners_pt, 4, ap.hl_corners.begin());
    ap.show_highlight = eff.show_highlight != 0;
    ap.pager_offset_x = eff.pager_offset_x_pt;
    ap.pager_offset_y = eff.pager_offset_y_pt;
    if (eff.has_hl_label_color) ap.palette.hl_label = ToRgba(eff.hl_label_color);
    if (eff.has_hl_comment_color) ap.palette.hl_comment = ToRgba(eff.hl_comment_color);
    ap.scroll_x = eff.scroll_x_pt;
    ap.preedit_below = eff.preedit_below != 0;
    ap.subpixel = eff.subpixel != 0;
    ap.comment_verbatim = eff.comment_verbatim != 0;
    ap.item_height_fixed = eff.item_height_fixed != 0;
    ap.card_compact = static_cast<float>(std::min<int>(eff.card_compact, 100)) / 100.0f;
    ap.overflow_scroll = eff.overflow_scroll != 0;

    suzu::render::RenderPipelineConfig pipe;
    pipe.render_template.kind = static_cast<suzu::render::RenderTemplateKind>(eff.template_kind);

    suzu::render::TextMeasurer measurer;
    if (measure_fn) {
      measurer = [measure_fn, measure_user_data](std::string_view utf8,
                                                 suzu::render::TextRole role,
                                                 float font_size_px,
                                                 int font_weight) -> suzu::render::TextMetrics {
        const SuzuRenderTextMetrics m =
            measure_fn(measure_user_data, utf8.data(), utf8.size(),
                       static_cast<uint8_t>(role), font_size_px, font_weight);
        return suzu::render::TextMetrics{m.width, m.height, m.baseline};
      };
    }

    const suzu::render::DisplayList& dl =
        session->core.Build(snap, ap, eff.dpi_scale, measurer, &pipe);
    session->c_commands.clear();
    session->c_commands.reserve(dl.commands.size());
    for (const suzu::render::DrawCommand& c : dl.commands) {
      SuzuRenderCommand cc{};
      cc.kind = static_cast<uint8_t>(c.kind);
      cc.layer = static_cast<uint8_t>(c.layer);
      cc.blend = static_cast<uint8_t>(c.blend);
      cc.text_role = static_cast<uint8_t>(c.text_role);
      cc.selected = c.selected ? 1 : 0;
      cc.dim = c.dim ? 1 : 0;
      cc.flags = static_cast<uint8_t>((c.flip_x ? 1 : 0) | (c.pixelated ? 2 : 0));
      cc.marker_kind = static_cast<uint8_t>(c.marker_kind);
      cc.material_id = c.material_id;
      cc.opacity = c.opacity;
      cc.rect = SuzuRenderRectF{c.rect.left, c.rect.top, c.rect.right, c.rect.bottom};
      cc.radius = c.radius;
      cc.stroke_width = c.stroke_width;
      cc.color = SuzuRenderRgba{c.color.r, c.color.g, c.color.b, c.color.a};
      cc.font_size_px = c.font_size_px;
      cc.font_weight = c.font_weight;
      cc.text_offset = c.text_offset;
      cc.text_length = c.text_length;
      cc.asset_id = c.asset_id;
      cc.shadow_sigma = c.shadow_sigma;
      const suzu::render::Corners corners = c.AllCorners();
      std::copy(corners.begin(), corners.end(), cc.corners);
      session->c_commands.push_back(cc);
    }

    std::memset(out_view, 0, sizeof(*out_view));
    out_view->struct_size = sizeof(SuzuRenderFrameView);
    out_view->abi_version = SUZU_RENDER_ABI_VERSION;
    out_view->canvas_w = dl.canvas_w;
    out_view->canvas_h = dl.canvas_h;
    out_view->panel_x = dl.panel_x;
    out_view->panel_y = dl.panel_y;
    out_view->panel_w = dl.panel_w;
    out_view->panel_h = dl.panel_h;
    out_view->allow_cleartype = dl.allow_cleartype ? 1 : 0;
    out_view->active_template = static_cast<uint8_t>(dl.active_template);
    out_view->commands = session->c_commands.data();
    out_view->command_count = session->c_commands.size();
    out_view->text_pool = dl.text_pool.data();
    out_view->text_pool_len = dl.text_pool.size();
    out_view->viewport = FromRect(dl.viewport);
    out_view->rows_w = dl.rows_w;
    session->c_cells.clear();
    for (const suzu::render::RectF& r : dl.cells) session->c_cells.push_back(FromRect(r));
    out_view->cells = session->c_cells.data();
    out_view->cell_count = session->c_cells.size();
    return 1;
  } catch (...) {
    return 0;
  }
}

int suzu_render_resize_pbgra(const uint8_t* src_pbgra,
                             int32_t src_w, int32_t src_h,
                             int32_t dst_w, int32_t dst_h,
                             float sharpen_amount,
                             uint8_t* dst_pbgra,
                             size_t dst_capacity) {
  try {
    if (!src_pbgra || !dst_pbgra || dst_w <= 0 || dst_h <= 0) return 0;
    const size_t uw = static_cast<size_t>(dst_w);
    const size_t uh = static_cast<size_t>(dst_h);
    if (uw > (std::numeric_limits<size_t>::max() / 4) / uh) return 0;
    const size_t needed = uw * uh * 4;
    if (dst_capacity < needed) return 0;

    std::vector<uint8_t> buf;
    suzu::render::ResizeOptions opt;
    opt.sharpen_amount = sharpen_amount;
    if (!suzu::render::ResizePbgraLinearLanczos3(src_pbgra, src_w, src_h, dst_w, dst_h, buf, opt)) {
      return 0;
    }
    if (buf.size() != needed) return 0;
    std::memcpy(dst_pbgra, buf.data(), needed);
    return 1;
  } catch (...) {
    return 0;
  }
}

void suzu_render_bytes_assign(SuzuRenderBytes* bytes, const uint8_t* data, size_t size) {
  try {
    if (bytes != nullptr && data != nullptr) bytes->data->assign(data, data + size);
  } catch (...) {
    bytes->data->clear();
  }
}

SuzuRenderScene* suzu_render_scene_load(const char* json_utf8, size_t json_len, SuzuRenderAssetFn asset_fn,
                                        void* asset_user_data, char* out_error, size_t error_capacity) {
  CopyError("", out_error, error_capacity);
  try {
    if (json_utf8 == nullptr) return nullptr;
    const suzu::render::SceneAssetLoader loader = [&](const std::string& name, std::vector<uint8_t>& out) {
      SuzuRenderBytes bytes{&out};
      return asset_fn != nullptr && asset_fn(asset_user_data, name.c_str(), &bytes) != 0 && !out.empty();
    };
    auto scene = std::make_unique<SuzuRenderScene>();
    std::string error;
    if (!suzu::render::LoadSceneTheme(std::string_view(json_utf8, json_len), loader, scene->theme, error)) {
      CopyError(error, out_error, error_capacity);
      return nullptr;
    }
    return scene.release();
  } catch (...) {
    CopyError("internal error", out_error, error_capacity);
    return nullptr;
  }
}

void suzu_render_scene_destroy(SuzuRenderScene* scene) {
  delete scene;
}

int suzu_render_scene_info(const SuzuRenderScene* scene, SuzuRenderSceneInfo* out_info) {
  if (scene == nullptr) return 0;
  const suzu::render::SceneTheme& t = scene->theme;
  SuzuRenderSceneInfo info{};
  info.animated = t.Animated() ? 1 : 0;
  info.has_template = t.has_layout_template ? 1 : 0;
  info.template_kind = static_cast<uint8_t>(t.layout_template);
  info.user_colors = t.user_colors ? 1 : 0;
  info.has_panel = t.panel.enabled ? 1 : 0;
  info.takes_text = (t.pixel != nullptr || t.transitions.select.TakesText()) ? 1 : 0;
  info.pixel = t.pixel != nullptr ? 1 : 0;
  info.panel_color = FromRgba(t.panel_color);
  info.selected_color = FromRgba(t.selected_color);
  info.name_utf8 = t.name.c_str();
  info.frost = t.panel.enabled ? t.frost : 0.0f;
  info.text_grid = t.pixel_text;
  info.hdr = t.linear ? t.hdr : 0.0f;
  return WriteOut(info, out_info);
}

int suzu_render_scene_text_colors(const SuzuRenderScene* scene, SuzuRenderBuildConfig* config) {
  if (scene == nullptr || config == nullptr || config->struct_size < sizeof(SuzuRenderBuildConfig)) return 0;
  try {
    suzu::render::Palette p;
    p.text = ToRgba(config->text_color);
    p.hl_fg = ToRgba(config->hl_fg_color);
    p.preedit = ToRgba(config->preedit_color);
    p.label = ToRgba(config->label_color);
    p.comment = ToRgba(config->comment_color);
    p.marker = ToRgba(config->marker_color);
    p.badge = ToRgba(config->badge_color);
    scene->theme.ApplyTextColors(p);
    config->text_color = FromRgba(p.text);
    config->hl_fg_color = FromRgba(p.hl_fg);
    config->preedit_color = FromRgba(p.preedit);
    config->label_color = FromRgba(p.label);
    config->comment_color = FromRgba(p.comment);
    config->marker_color = FromRgba(p.marker);
    config->badge_color = FromRgba(p.badge);
    suzu::render::Appearance ap;
    ap.orientation = config->vertical != 0 ? suzu::render::LayoutOrientation::kVertical : suzu::render::LayoutOrientation::kHorizontal;
    const std::pair<float*, float*> spaces[] = {
        {&config->item_gap_pt, &ap.item_gap},         {&config->item_height_pt, &ap.item_height},
        {&config->item_padding_x_pt, &ap.item_padding_x}, {&config->item_padding_left_pt, &ap.item_padding_left},
        {&config->item_padding_right_pt, &ap.item_padding_right}, {&config->row_gap_pt, &ap.row_gap},
        {&config->line_gap_pt, &ap.line_gap},         {&config->pager_offset_x_pt, &ap.pager_offset_x}};
    for (const auto& [from, to] : spaces) *to = *from;
    scene->theme.ApplyLayout(ap);
    for (const auto& [from, to] : spaces) *from = *to;
    config->card_compact = static_cast<uint8_t>(std::lround(ap.card_compact * 100.0f));
    return 1;
  } catch (...) {
    return 0;
  }
}

SuzuRenderScene* suzu_render_scene_adjust(const SuzuRenderScene* scene, const SuzuRenderSceneAdjust* adjust) {
  if (scene == nullptr || adjust == nullptr || adjust->struct_size < sizeof(SuzuRenderSceneAdjust)) return nullptr;
  try {
    auto out = std::make_unique<SuzuRenderScene>(*scene);
    suzu::render::SceneAdjust a;
    a.light = adjust->light;
    a.shadow = adjust->shadow;
    a.speed = adjust->speed;
    a.recolor = adjust->recolor != 0;
    a.panel = ToRgba(adjust->panel);
    a.selected = ToRgba(adjust->selected);
    out->theme.Adjust(a);
    return out.release();
  } catch (...) {
    return nullptr;
  }
}

SuzuRenderList* suzu_render_list_copy(const SuzuRenderSession* session) {
  try {
    return session == nullptr ? nullptr : new SuzuRenderList{session->core.CurrentList()};
  } catch (...) {
    return nullptr;
  }
}

SuzuRenderList* suzu_render_list_notice(int32_t width_px, int32_t height_px, float radius_px, int as_selected) {
  if (width_px <= 0 || height_px <= 0) return nullptr;
  try {
    suzu::render::RenderSession session;
    return new SuzuRenderList{session.BuildNotice(width_px, height_px, radius_px, as_selected != 0)};
  } catch (...) {
    return nullptr;
  }
}

void suzu_render_list_destroy(SuzuRenderList* list) {
  delete list;
}

SuzuRenderSceneCanvas* suzu_render_scene_canvas_create(void) {
  try {
    return new SuzuRenderSceneCanvas();
  } catch (...) {
    return nullptr;
  }
}

void suzu_render_scene_canvas_destroy(SuzuRenderSceneCanvas* canvas) {
  delete canvas;
}

void suzu_render_scene_canvas_set_backdrop(SuzuRenderSceneCanvas* canvas, int ready) {
  if (canvas != nullptr) canvas->backdrop = ready != 0;
}

void suzu_render_scene_canvas_set_headroom(SuzuRenderSceneCanvas* canvas, float headroom) {
  if (canvas != nullptr) canvas->renderer.SetHeadroom(headroom);
}

void suzu_render_scene_canvas_set_threads(SuzuRenderSceneCanvas* canvas, int32_t threads) {
  if (canvas == nullptr) return;
  try {
    canvas->renderer.SetThreads(threads);
  } catch (...) {  // 开不了线程就照旧一个人画
  }
}

void suzu_render_scene_canvas_set_roomy(SuzuRenderSceneCanvas* canvas, int roomy) {
  if (canvas != nullptr) canvas->frame.roomy = roomy != 0;
}

void suzu_render_scene_canvas_set_view(SuzuRenderSceneCanvas* canvas, const SuzuRenderRectF* view) {
  if (canvas != nullptr) canvas->view = view == nullptr ? suzu::render::RectF{} : suzu::render::RectF{view->left, view->top, view->right, view->bottom};
}

void suzu_render_scene_canvas_set_reduced_motion(SuzuRenderSceneCanvas* canvas, int reduced) {
  if (canvas != nullptr) canvas->reduced_motion = reduced != 0;
}

void suzu_render_scene_canvas_restart(SuzuRenderSceneCanvas* canvas, double now) {
  if (canvas != nullptr) canvas->motion.Suspend(now);
}

void suzu_render_scene_canvas_play(SuzuRenderSceneCanvas* canvas, int event) {
  if (canvas != nullptr && event >= 0 && event <= static_cast<int>(suzu::render::kSceneEvents)) canvas->motion.reactions.Play(static_cast<suzu::render::SceneEvent>(event));
}

void suzu_render_scene_canvas_hold_state(SuzuRenderSceneCanvas* canvas, int part_kind, int part_index, int state) {
  if (canvas != nullptr) canvas->motion.reactions.Hold(part_kind, part_index, state);
}

int suzu_render_scene_canvas_set_text(SuzuRenderSceneCanvas* canvas, const uint8_t* dry, const uint8_t* wet, int32_t width,
                                      int32_t height, int32_t stride, int32_t margin) {
  if (canvas == nullptr) return 0;
  try {
    suzu::render::PixelInk ink;
    if (dry != nullptr && wet != nullptr) {
      if (width <= 0 || height <= 0 || margin < 0 || stride < width * 4) return 0;
      const size_t n = static_cast<size_t>(stride) * static_cast<size_t>(height);
      ink.dry.assign(dry, dry + n), ink.wet.assign(wet, wet + n);
      ink.width = width, ink.height = height, ink.stride = stride, ink.margin = margin;
    }
    canvas->renderer.SetInk(std::move(ink));
    return 1;
  } catch (...) {
    return 0;
  }
}

int suzu_render_scene_draw(SuzuRenderSceneCanvas* canvas, const SuzuRenderList* list, const SuzuRenderScene* scene,
                           float dpi_scale, double elapsed_s, size_t max_pixels, SuzuRenderSceneImage* out_image) {
  if (canvas == nullptr || list == nullptr || scene == nullptr || out_image == nullptr) return 0;
  try {
    if (!suzu::render::BuildSceneWithMotion(list->list, scene->theme, dpi_scale, elapsed_s, canvas->motion,
                                            canvas->reduced_motion, canvas->frame, max_pixels)) return 0;
    if (canvas->backdrop) suzu::render::ShowBackdrop(scene->theme, canvas->frame);
    const suzu::render::RectF view = std::exchange(canvas->view, {});
    if (!view.Empty()) {
      const auto edge = [](float v, int origin) { return static_cast<int>(std::clamp(std::floor(v), -1e6f, 1e6f)) + origin; };
      canvas->renderer.SetView(edge(view.left, canvas->frame.origin_x), edge(view.top, canvas->frame.origin_y),
                               edge(view.right, canvas->frame.origin_x) + 1, edge(view.bottom, canvas->frame.origin_y) + 1);
    }
    if (!canvas->renderer.Render(canvas->frame.scene, canvas->pixels)) return 0;
    SuzuRenderSceneImage image{};
    image.width = canvas->frame.scene.width;
    image.height = canvas->frame.scene.height;
    image.origin_x = canvas->frame.origin_x;
    image.origin_y = canvas->frame.origin_y;
    image.clipped = canvas->frame.clipped ? 1 : 0;
    image.settling = canvas->frame.settling ? 1 : 0;
    image.pbgra = canvas->pixels.empty() ? nullptr : canvas->pixels.data();
    image.pbgra_size = canvas->pixels.size();
    image.peak = canvas->renderer.Peak();
    if (const auto& wide = canvas->renderer.Extended(); !wide.empty()) image.extended_rgba = wide.data(), image.extended_size = wide.size() * sizeof(wide[0]);
    if (const auto& r = canvas->frame.solid; !r.Empty()) image.solid = {r.left, r.top, r.right, r.bottom};
    if (const auto& pixel = canvas->frame.scene.pixel; pixel != nullptr) image.solid = {pixel->solid.left, pixel->solid.top, pixel->solid.right, pixel->solid.bottom};
    return WriteOut(image, out_image);
  } catch (...) {
    return 0;
  }
}

int suzu_render_scene_consumes(const SuzuRenderCommand* command) {
  if (command == nullptr) return 0;
  suzu::render::DrawCommand c{};
  c.kind = static_cast<suzu::render::DrawOpKind>(command->kind);
  c.layer = static_cast<suzu::render::RenderLayer>(command->layer);
  return suzu::render::SceneConsumes(c) ? 1 : 0;
}

float suzu_render_scene_text_lift(const SuzuRenderScene* scene, int selected, float dpi_scale) {
  if (scene == nullptr) return 0.0f;
  suzu::render::DrawCommand c{};
  c.selected = selected != 0;
  return suzu::render::SceneTextLift(scene->theme, c, dpi_scale);
}

size_t suzu_render_segmented_stroke(const SuzuRenderSegmentedStroke* stroke, SuzuRenderPathPoint* out_points, size_t capacity) {
  if (stroke == nullptr || stroke->struct_size < sizeof(SuzuRenderSegmentedStroke)) return 0;
  try {
    suzu::render::SegmentedStroke s;
    std::copy_n(stroke->sides, 4, s.sides.begin());
    std::copy_n(stroke->corners, 4, s.corners.begin());
    std::copy_n(stroke->spans, 4, s.spans.begin());
    s.round = stroke->round_caps != 0;
    const suzu::render::RectF rect{stroke->rect.left, stroke->rect.top, stroke->rect.right, stroke->rect.bottom};
    suzu::render::Corners corners = suzu::render::EvenCorners(stroke->corner);
    if (stroke->own_radii != 0) std::copy_n(stroke->radii, 4, corners.begin());
    size_t n = 0;
    for (const auto& loop : suzu::render::BuildSegmentedStroke(rect, corners, stroke->chamfer != 0, s)) {
      for (size_t i = 0; i < loop.size(); ++i, ++n) {
        if (out_points != nullptr && n < capacity) out_points[n] = {loop[i].x, loop[i].y, i == 0 ? 1 : 0};
      }
    }
    return n;
  } catch (...) {
    return 0;
  }
}

int suzu_render_parse_ramp(const char* text_utf8, SuzuRenderRamp* out) {
  if (out == nullptr) return 0;
  *out = SuzuRenderRamp{};
  try {
    suzu::render::ColorRamp ramp;
    if (text_utf8 == nullptr || !suzu::render::ParseRamp(text_utf8, ramp)) return 0;
    out->count = ramp.count;
    for (size_t i = 0; i < static_cast<size_t>(ramp.count); ++i) out->colors[i] = FromRgba(ramp.color[i]), out->stops[i] = ramp.at[i];
    return 1;
  } catch (...) {
    return 0;
  }
}

int suzu_render_text_style_kind(const SuzuRenderTextStyle* style) {
  if (style == nullptr || style->struct_size < sizeof(SuzuRenderTextStyle)) return 0;
  const suzu::render::TextStyle s = ToTextStyle(*style);
  return s.Replaces() ? 2 : s.Any() ? 1 : 0;
}

int suzu_render_paint_text(const uint8_t* text, int32_t width, int32_t height, const SuzuRenderTextRun* runs, size_t run_count,
                           const SuzuRenderTextStyle* style, const uint8_t* image, int32_t image_width, int32_t image_height,
                           float scale, uint8_t* back, uint8_t* front) {
  if (text == nullptr || width <= 0 || height <= 0 || (runs == nullptr && run_count > 0) || style == nullptr ||
      style->struct_size < sizeof(SuzuRenderTextStyle) || back == nullptr || front == nullptr || !(scale > 0.0f)) return 0;
  try {
    std::vector<suzu::render::TextRun> all;
    for (size_t i = 0; i < run_count; ++i) {
      const SuzuRenderRectF& b = runs[i].box;
      all.push_back({{b.left, b.top, b.right, b.bottom}, ToRgba(runs[i].color)});
    }
    suzu::render::TextImage picture;
    if (image != nullptr && image_width > 0 && image_height > 0) picture = {image, image_width, image_height};
    suzu::render::PaintText(text, width, height, all, ToTextStyle(*style), picture, scale, back, front);
    return 1;
  } catch (...) {
    return 0;
  }
}

size_t suzu_render_list_hit_regions(const SuzuRenderList* list, SuzuRenderHitRegion* out_regions, size_t capacity) {
  if (list == nullptr) return 0;
  try {
    const auto regions = suzu::render::CollectHitRegions(list->list);
    for (size_t i = 0; out_regions != nullptr && i < std::min(capacity, regions.size()); ++i) {
      out_regions[i] = {static_cast<int32_t>(regions[i].kind), regions[i].selected ? 1 : 0, FromRect(regions[i].rect)};
    }
    return regions.size();
  } catch (...) {
    return 0;
  }
}

size_t suzu_render_scene_parts(const SuzuRenderList* list, const SuzuRenderScene* scene, float dpi_scale,
                               SuzuRenderScenePart* out_parts, size_t capacity) {
  if (list == nullptr || scene == nullptr) return 0;
  try {
    const auto parts = suzu::render::CollectSceneParts(list->list, scene->theme, dpi_scale);
    for (size_t i = 0; out_parts != nullptr && i < std::min(capacity, parts.size()); ++i) {
      const suzu::render::ScenePart& p = parts[i];
      out_parts[i] = {static_cast<int32_t>(p.kind), p.index, p.behind ? 1 : 0, p.x, p.y, p.half_w, p.half_h,
                      p.tilt, p.stroke, FromRect(p.anchor)};
    }
    return parts.size();
  } catch (...) {
    return 0;
  }
}

int suzu_render_check_model(const uint8_t* data, size_t size, char* out_error, size_t error_capacity) {
  CopyError("", out_error, error_capacity);
  try {
    suzu::render::Mesh mesh;
    std::string error = "empty file";
    if (data != nullptr && size > 0 && suzu::render::LoadGlbMesh(data, size, mesh, error)) {
      if (!mesh.glass_textured) return 1;
      error = "textures on transmission are not supported";
    }
    CopyError(error, out_error, error_capacity);
    return 0;
  } catch (...) {
    CopyError("internal error", out_error, error_capacity);
    return 0;
  }
}

int suzu_render_model_glass(const uint8_t* data, size_t size, SuzuRenderModelGlass* out) {
  using namespace suzu::render;
  if (out == nullptr) return 0;
  *out = SuzuRenderModelGlass{};
  try {
    Mesh mesh;
    std::string error;
    if (data == nullptr || size == 0 || !LoadGlbMesh(data, size, mesh, error) || mesh.parts.empty()) return 0;
    const auto own = std::find_if(mesh.parts.begin(), mesh.parts.end(), [](const Mesh::Part& p) { return p.glass.on; });
    const Mesh::Part& p = own != mesh.parts.end() ? *own : mesh.parts.front();
    SceneRefract plain{};
    plain.on = true;
    out->transmits = mesh.Transmits() ? 1 : 0, out->textured = mesh.coords.empty() ? 0 : 1;
    out->amount = ClearAmount(plain, mesh, p), out->ior = p.glass.ior, out->dispersion = p.glass.dispersion;
    out->density = p.glass.density >= 0.0f ? p.glass.density : kDensity;
    const LinearColor& tint = p.glass.on ? p.glass.tint : p.material.base;
    const float rgb[3] = {tint.r, tint.g, tint.b};
    for (size_t i = 0; i < 3; ++i) out->tint[i] = static_cast<uint8_t>(EncodeTable()[static_cast<size_t>(std::clamp(rgb[i], 0.0f, 1.0f) * 4096.0f)] * 255.0f + 0.5f);
    return 1;
  } catch (...) {
    return 0;
  }
}

float suzu_render_pixel_font_grid(const char* family_utf8) {
  return family_utf8 != nullptr ? suzu::render::pixel_text::OwnGrid(family_utf8) : 0.0f;
}

float suzu_render_pixel_cell(float unit) { return suzu::render::pixel_text::CellSize(unit); }

int suzu_render_pixel_has_color(const uint8_t* cells, int32_t width, int32_t height, const uint8_t ink[3]) {
  if (cells == nullptr || ink == nullptr || width <= 0 || height <= 0) return 0;
  try {
    const size_t size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    return suzu::render::pixel_text::HasColor({width, height, {cells, cells + size}}, {ink[0], ink[1], ink[2]}) ? 1 : 0;
  } catch (...) {
    return 0;
  }
}

int32_t suzu_render_pixel_mark(int32_t kind, float side, float line, float cell, const uint8_t ink[3], uint8_t* out, size_t out_capacity) {
  if (ink == nullptr || out == nullptr || kind < 0 || kind > 2 || !(side > 0.0f) || !(line > 0.0f) || !(cell >= 1.0f)) return 0;
  try {
    namespace pixel = suzu::render::pixel_text;
    constexpr suzu::render::MarkerKind kinds[] = {suzu::render::MarkerKind::kNested, suzu::render::MarkerKind::kPetals, suzu::render::MarkerKind::kCombo};
    const float fine = pixel::MarkCell(side, cell);
    const pixel::Block mark = pixel::Enlarge(pixel::Mark(kinds[kind], side / fine, line / fine, {ink[0], ink[1], ink[2]}), fine);
    if (mark.pixels.empty() || mark.pixels.size() > out_capacity) return 0;
    std::copy(mark.pixels.begin(), mark.pixels.end(), out);
    return mark.width;
  } catch (...) {
    return 0;
  }
}

int suzu_render_pixel_text(const uint8_t* cells, int32_t width, int32_t height, const uint8_t* fine, int32_t fine_scale,
                           const uint8_t ink[3], int local, float cell, uint8_t* out, size_t out_capacity) {
  if (cells == nullptr || ink == nullptr || out == nullptr || width <= 0 || height <= 0 || !(cell > 0.0f)) return 0;
  try {
    namespace pixel = suzu::render::pixel_text;
    const size_t size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    const pixel::Ink color{ink[0], ink[1], ink[2]};
    pixel::Block b{width, height, {cells, cells + size}};
    pixel::Harden(b, local != 0, color);
    if (fine != nullptr && fine_scale > 1) {
      const size_t n = static_cast<size_t>(fine_scale);
      pixel::Refine(b, {width * fine_scale, height * fine_scale, {fine, fine + size * n * n}}, fine_scale, color);
    }
    const pixel::Block big = pixel::Enlarge(b, cell);
    if (big.pixels.empty() || big.pixels.size() > out_capacity) return 0;
    std::copy(big.pixels.begin(), big.pixels.end(), out);
    return 1;
  } catch (...) {
    return 0;
  }
}

}  // extern "C"
