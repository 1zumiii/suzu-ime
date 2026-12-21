#pragma once

// Suzu Render Core 稳定纯 C ABI：供 Swift（macOS）、C#（Windows 设置预览）、C++ 跨语言绑定。
// 所有结构体均为 POD 且带 struct_size / abi_version，不跨边界传递 STL 对象，所有入口拦截异常。

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SUZU_RENDER_ABI_VERSION 1u
#define SUZU_RENDER_FRAME_PIECE_COUNT 8u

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

typedef struct SuzuRenderShadowStyle {
  float radius_pt;
  float spread_pt;
  float offset_x_pt;
  float offset_y_pt;
  SuzuRenderRgba color;
} SuzuRenderShadowStyle;

typedef struct SuzuRenderFramePart {
  uint32_t asset_id;
  int32_t img_w;
  int32_t img_h;
  float scale;
  float x_pt;
  float y_pt;
  uint8_t edge;       // 0=Tile, 1=Stretch
  uint8_t pixelated;  // 0/1
  uint8_t reserved[2];
} SuzuRenderFramePart;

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
  uint8_t template_kind;  // 0=ClassicBar, 1=FloatingPill, 2=CardGrid, 3=MinimalInline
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

  // ---- v1.1 完整外观扩展字段（尾部追加，支持旧结构体前向兼容） ----
  int32_t font_weight;
  int32_t label_weight;
  int32_t highlight_weight;
  float padding_x_pt;
  float padding_y_pt;
  float item_gap_pt;
  float row_gap_pt;
  float item_padding_x_pt;
  float item_height_pt;
  float label_gap_pt;
  float min_width_pt;
  float max_width_pt;
  uint8_t show_ai_badge;
  uint8_t vertical_pager_inline;
  uint8_t highlight_shadow;
  uint8_t decorations_enabled;
  float badge_scale;
  float badge_offset_x_pt;
  float badge_offset_y_pt;
  SuzuRenderRgba preedit_color;
  SuzuRenderRgba label_color;
  SuzuRenderRgba comment_color;
  SuzuRenderRgba marker_color;
  SuzuRenderRgba badge_color;
  SuzuRenderShadowStyle shadow;
  SuzuRenderShadowStyle hl_shadow;

  // 背景图与滚动
  uint32_t background_asset_id;
  int32_t background_img_w;
  int32_t background_img_h;
  uint8_t background_fit;        // 0=Fill, 1=Fit, 2=Height
  uint8_t background_repeat;
  uint8_t background_scroll;
  uint8_t background_pixelated;
  float background_align;
  float background_scroll_speed_pt;
  SuzuRenderRgba background_mask_color;
  double elapsed_s;

  // 九宫格花边（TopLeft, Top, TopRight, Left, Right, BottomLeft, Bottom, BottomRight）
  SuzuRenderFramePart frame_parts[SUZU_RENDER_FRAME_PIECE_COUNT];

  // 可选 UTF-8 文本覆写（为空时用默认）
  const char* ai_badge_utf8;
  const char* pager_prev_utf8;
  const char* pager_next_utf8;
} SuzuRenderBuildConfig;

// v1 最小前向兼容结构体大小（截至 widget_y_pt）
#define SUZU_RENDER_BUILD_CONFIG_V1_MIN_SIZE \
  (offsetof(SuzuRenderBuildConfig, widget_y_pt) + sizeof(float))

typedef struct SuzuRenderCommand {
  uint8_t kind;
  uint8_t layer;
  uint8_t blend;
  uint8_t text_role;
  uint8_t selected;
  uint8_t dim;
  uint8_t flags;        // bit0: flip_x, bit1: pixelated
  uint8_t marker_kind;  // 0=Custom, 1=Hollow, 2=Petals, 3=Combo, 4=Nested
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
