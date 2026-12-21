#include "suzu/render/c_api.h"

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
    if (config->struct_size != sizeof(SuzuRenderBuildConfig) ||
        config->abi_version != SUZU_RENDER_ABI_VERSION) {
      return 0;
    }

    suzu::render::CandidateSnapshot snap;
    if (preedit) snap.preedit = preedit;
    snap.highlighted = highlighted;
    snap.page_no = config->page_no;
    snap.is_last_page = config->is_last_page != 0;
    snap.candidates.reserve(candidate_count);
    for (size_t i = 0; i < candidate_count; ++i) {
      suzu::render::CandidateItem item;
      if (candidates && candidates[i].label) item.label = candidates[i].label;
      if (candidates && candidates[i].text) item.text = candidates[i].text;
      if (candidates && candidates[i].comment) item.comment = candidates[i].comment;
      snap.candidates.push_back(std::move(item));
    }

    suzu::render::Appearance ap;
    ap.orientation = config->vertical ? suzu::render::LayoutOrientation::kVertical
                                      : suzu::render::LayoutOrientation::kHorizontal;
    ap.show_preedit = config->show_preedit != 0;
    ap.show_comment = config->show_comment != 0;
    ap.show_comment_text = config->show_comment_text != 0;
    ap.show_model_badge = config->show_model_badge != 0;
    ap.show_pager = config->show_pager != 0;
    if (config->font_size_pt > 0.0f) ap.font_size = config->font_size_pt;
    if (config->label_font_size_pt > 0.0f) ap.label_font_size = config->label_font_size_pt;
    ap.corner_radius = config->corner_radius_pt;
    ap.border_width = config->border_width_pt;
    ap.shadow_mode = static_cast<suzu::render::ShadowMode>(config->shadow_mode);
    ap.palette.bg = ToRgba(config->bg_color);
    ap.palette.border = ToRgba(config->border_color);
    ap.palette.text = ToRgba(config->text_color);
    ap.palette.hl_bg = ToRgba(config->hl_bg_color);
    ap.palette.hl_fg = ToRgba(config->hl_fg_color);
    ap.widget_asset_id = config->widget_asset_id;
    ap.widget_img_w = config->widget_img_w;
    ap.widget_img_h = config->widget_img_h;
    ap.widget_height = config->widget_height_pt;
    ap.widget_anchor = config->widget_anchor;
    ap.widget_x = config->widget_x_pt;
    ap.widget_y = config->widget_y_pt;
    ap.widget_flipped = config->widget_flipped != 0;
    ap.widget_pixelated = config->widget_pixelated != 0;

    suzu::render::RenderPipelineConfig pipe;
    pipe.render_template.kind = static_cast<suzu::render::RenderTemplateKind>(config->template_kind);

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
        session->core.Build(snap, ap, config->dpi_scale, measurer, &pipe);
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
