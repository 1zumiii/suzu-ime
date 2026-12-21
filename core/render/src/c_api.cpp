#include "suzu/render/c_api.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/image_ops.h"

struct SuzuRenderSession {
  suzu::render::RenderSession core;
  std::vector<SuzuRenderCommand> c_commands;
};

namespace {

suzu::render::Rgba ToRgba(SuzuRenderRgba c) noexcept {
  return suzu::render::Rgba{c.r, c.g, c.b, c.a};
}

suzu::render::ShadowStyle ToShadow(const SuzuRenderShadowStyle& s) noexcept {
  return suzu::render::ShadowStyle{
      s.radius_pt, s.spread_pt, s.offset_x_pt, s.offset_y_pt, ToRgba(s.color)};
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

}  // extern "C"
