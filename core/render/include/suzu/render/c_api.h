#pragma once

// Suzu Render Core 稳定纯 C ABI：供 Swift（macOS）、C#（Windows 设置预览）、C++ 跨语言绑定。
// 所有结构体均为 POD 且带 struct_size / abi_version，不跨边界传递 STL 对象，所有入口拦截异常。

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SUZU_RENDER_ABI_VERSION 1u

typedef struct SuzuRenderSession SuzuRenderSession;

typedef struct SuzuRenderRgba {
  uint8_t r;
  uint8_t g;
  uint8_t b;
  uint8_t a;
} SuzuRenderRgba;

typedef struct SuzuRenderRectF {
  float left;
  float top;
  float right;
  float bottom;
} SuzuRenderRectF;

typedef struct SuzuRenderTextMetrics {
  float width;
  float height;
  float baseline;
} SuzuRenderTextMetrics;

typedef SuzuRenderTextMetrics (*SuzuRenderMeasureFn)(
    void* user_data,
    const char* utf8,
    size_t utf8_len,
    uint8_t text_role,
    float font_size_px,
    int32_t font_weight);

typedef struct SuzuRenderCandidate {
  const char* label;
  const char* text;
  const char* comment;
} SuzuRenderCandidate;

typedef struct SuzuRenderBuildConfig {
  uint32_t struct_size;   // 必须设为 sizeof(SuzuRenderBuildConfig)
  uint32_t abi_version;   // 必须设为 SUZU_RENDER_ABI_VERSION
  uint8_t vertical;
  uint8_t show_preedit;
  uint8_t show_comment;
  uint8_t show_comment_text;
  uint8_t show_model_badge;
  uint8_t show_pager;
  uint8_t template_kind;  // 0=ClassicBar, 1=FloatingPill, ...
  uint8_t shadow_mode;    // 0=None, 1=System, 2=Custom
  float font_size_pt;
  float label_font_size_pt;
  float corner_radius_pt;
  float border_width_pt;
  float dpi_scale;
  int32_t page_no;
  uint8_t is_last_page;
  uint8_t widget_flipped;
  uint8_t widget_pixelated;
  uint8_t reserved0;
  SuzuRenderRgba bg_color;
  SuzuRenderRgba border_color;
  SuzuRenderRgba text_color;
  SuzuRenderRgba hl_bg_color;
  SuzuRenderRgba hl_fg_color;
  uint32_t widget_asset_id;
  int32_t widget_img_w;
  int32_t widget_img_h;
  float widget_height_pt;
  float widget_anchor;
  float widget_x_pt;
  float widget_y_pt;
} SuzuRenderBuildConfig;

typedef struct SuzuRenderCommand {
  uint8_t kind;
  uint8_t layer;
  uint8_t blend;
  uint8_t text_role;
  uint8_t selected;
  uint8_t dim;
  uint8_t flags;  // bit0: flip_x, bit1: pixelated
  uint8_t reserved0;
  uint32_t material_id;
  float opacity;
  SuzuRenderRectF rect;
  float radius;
  float stroke_width;
  SuzuRenderRgba color;
  float font_size_px;
  int32_t font_weight;
  uint32_t text_offset;
  uint32_t text_length;
  uint32_t asset_id;
  float shadow_sigma;
} SuzuRenderCommand;

typedef struct SuzuRenderFrameView {
  uint32_t struct_size;
  uint32_t abi_version;
  int32_t canvas_w;
  int32_t canvas_h;
  int32_t panel_x;
  int32_t panel_y;
  int32_t panel_w;
  int32_t panel_h;
  uint8_t allow_cleartype;
  uint8_t active_template;
  uint8_t reserved0[2];
  const SuzuRenderCommand* commands;
  size_t command_count;
  const char* text_pool;
  size_t text_pool_len;
} SuzuRenderFrameView;

uint32_t suzu_render_abi_version(void);
void suzu_render_default_config(SuzuRenderBuildConfig* out_config);

SuzuRenderSession* suzu_render_session_create(void);
void suzu_render_session_destroy(SuzuRenderSession* session);

// 构建候选框 DisplayList；返回 1 表示成功，0 表示参数无效或内部错误
int suzu_render_build(SuzuRenderSession* session,
                      const SuzuRenderBuildConfig* config,
                      const char* preedit,
                      const SuzuRenderCandidate* candidates,
                      size_t candidate_count,
                      int32_t highlighted,
                      SuzuRenderMeasureFn measure_fn,
                      void* measure_user_data,
                      SuzuRenderFrameView* out_view);

// 跨平台线性光预乘 Lanczos-3 缩放（PBGRA 字节序，dst_capacity 必须 >= dst_w * dst_h * 4）
int suzu_render_resize_pbgra(const uint8_t* src_pbgra,
                             int32_t src_w, int32_t src_h,
                             int32_t dst_w, int32_t dst_h,
                             float sharpen_amount,
                             uint8_t* dst_pbgra,
                             size_t dst_capacity);

#ifdef __cplusplus
}
#endif
