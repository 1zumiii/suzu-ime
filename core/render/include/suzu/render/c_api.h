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

  // ---- v1.2 平台排版口径（尾部追加）。含义见 types.h 的 Appearance，默认值保持原有排版 ----
  const char* label_suffix_utf8;  // 为空指针时用 "."
  float label_rise_pt;
  float comment_font_size_pt;
  float comment_gap_pt;
  float secondary_opacity;
  float preedit_height_pt;
  float preedit_padding_x_pt;
  float min_height_pt;
  float pager_cell_width_pt;
  float scroll_x_pt;
  uint8_t preedit_below;
  uint8_t subpixel;
  uint8_t comment_verbatim;
  uint8_t item_height_fixed;
  uint8_t overflow_scroll;
  uint8_t reserved1[3];
  uint32_t reserved2;       // 补齐旧版结构体末尾的空隙
  float pager_spacing_pt;
  uint32_t reserved3;       // 补齐旧版结构体末尾的空隙
  float label_offset_x_pt;  // 序号、候选文字、注释的平移，x 向右、y 向上为正
  float label_offset_y_pt;
  float text_offset_x_pt;
  float text_offset_y_pt;
  float comment_offset_x_pt;
  float comment_offset_y_pt;
  // 含义与默认值见 types.h 的同名字段，小于 0 或为 0 时跟随
  float highlight_font_size_pt;
  float padding_left_pt;
  float padding_top_pt;
  float padding_right_pt;
  float padding_bottom_pt;
  float item_padding_left_pt;
  float item_padding_right_pt;
  float line_gap_pt;
  float hl_corner_radius_pt;
  float hl_height_pt;
  float pager_offset_x_pt;
  float pager_offset_y_pt;
  SuzuRenderRgba hl_label_color;    // 对应的 has_ 为 0 时按 hl_fg_color
  SuzuRenderRgba hl_comment_color;
  uint8_t has_hl_label_color;
  uint8_t has_hl_comment_color;
  uint8_t reserved4[6];
  float corners_pt[4];      // 底板四个角（左上、右上、右下、左下）单独的圆角，小于 0 的跟随 corner_radius_pt
  float hl_corners_pt[4];   // 选中底板的，小于 0 的跟随 hl_corner_radius_pt
  uint8_t show_highlight;   // 为 0 时不画选中底板，那条指令仍在，opacity 为 0
  uint8_t card_compact;     // 0 到 100：横排卡片右侧与序号等宽的留空去掉百分之几
  uint8_t reserved5[6];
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
  float corners[4];  // 四个角各自的圆角，顺序同上。四角相同时都等于 radius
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
  SuzuRenderRectF viewport;  // 候选列表的可见范围
  float rows_w;              // 列表全部内容的宽度，大于 viewport 宽度时可以滚动
  const SuzuRenderRectF* cells;  // 每个候选的格子，未按 viewport 裁剪
  size_t cell_count;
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

// ---- 像素化文字 ----
//
// 步骤：按字号除以“一格多大”的字号，把字写在每格一个像素的小画布上；画布里有 emoji 时再按 fine_scale 倍（建议 8）写一遍；
// 两张一起交给 suzu_render_pixel_text，得到放大好的图。

// 像素字体名字里写着自己是几格画的，没写返回 0
float suzu_render_pixel_font_grid(const char* family_utf8);
// 一格多少像素；返回 0 时不到一个像素，字照原样画
float suzu_render_pixel_cell(float unit);
// 有没有不是文字颜色的格子
int suzu_render_pixel_has_color(const uint8_t* cells, int32_t width, int32_t height, const uint8_t ink[3]);
// 图都是预乘四通道，行间没有空隙；ink 是文字颜色，通道次序与图相同。fine 可以为 NULL。
// local：字体本来不是像素字体时为 1。输出宽高是 ceil(width * cell)、ceil(height * cell)，成功返回 1
int suzu_render_pixel_text(const uint8_t* cells, int32_t width, int32_t height,
                           const uint8_t* fine, int32_t fine_scale,
                           const uint8_t ink[3], int local, float cell,
                           uint8_t* out, size_t out_capacity);
// 像素主题里的 AI 标记，直接按格子画。kind：0 空心菱形套实心小菱形，1 四瓣，2 空心菱形套四瓣。
// side 和 line 是边长和线宽，像素；cell 是候选文字一格多大，标记的格子不会更粗。
// 输出是正方形，返回边长（像素）；out 放不下或参数不对时返回 0。边长不超过 side + 2 * cell
int32_t suzu_render_pixel_mark(int32_t kind, float side, float line, float cell, const uint8_t ink[3], uint8_t* out, size_t out_capacity);

// ---- 场景主题 ----
//
// 句柄之间互不引用，可以各自先销毁。SuzuRenderScene 与 SuzuRenderList 建好后不再改变，可以跨线程共用；
// SuzuRenderSession 与 SuzuRenderSceneCanvas 同一时刻只能由一个线程使用。
// 带 struct_size 的输出结构体由调用方先填好 struct_size，只写入它放得下的字段。

typedef struct SuzuRenderScene SuzuRenderScene;              // 读好的场景主题
typedef struct SuzuRenderList SuzuRenderList;                // 一次排版结果的副本
typedef struct SuzuRenderSceneCanvas SuzuRenderSceneCanvas;  // 渲染器与像素缓冲，几何缓存跨帧复用
typedef struct SuzuRenderBytes SuzuRenderBytes;

// 读取主题引用的模型。name 不含路径；读到后用 suzu_render_bytes_assign 交回并返回 1，读不到返回 0
typedef int (*SuzuRenderAssetFn)(void* user_data, const char* name, SuzuRenderBytes* out);
void suzu_render_bytes_assign(SuzuRenderBytes* bytes, const uint8_t* data, size_t size);

// 读主题 JSON。失败返回空指针，out_error 里是原因（英文，必以 NUL 结尾）
SuzuRenderScene* suzu_render_scene_load(const char* json_utf8,
                                        size_t json_len,
                                        SuzuRenderAssetFn asset_fn,
                                        void* asset_user_data,
                                        char* out_error,
                                        size_t error_capacity);
void suzu_render_scene_destroy(SuzuRenderScene* scene);

typedef struct SuzuRenderSceneInfo {
  uint32_t struct_size;
  uint8_t animated;        // 为 0 时不必开定时器
  uint8_t has_template;    // 主题指定了排版模板，覆盖用户的设置
  uint8_t template_kind;   // 取值同 SuzuRenderBuildConfig::template_kind
  uint8_t user_colors;     // 颜色跟随用户：总是用当前配色调用 suzu_render_scene_adjust
  uint8_t has_panel;       // 有整块底板
  uint8_t takes_text;      // 文字要交给场景画，见 suzu_render_scene_canvas_set_text
  uint8_t pixel;           // 像素装置：没选中的标记只是一道刻痕，与注释同色
  uint8_t reserved0;
  SuzuRenderRgba panel_color;  // 主题自己的底板色与选中色
  SuzuRenderRgba selected_color;
  const char* name_utf8;   // 显示名，与 scene 同寿命
  float frost;             // 大于 0 时底板想透出背后模糊过的画面，见 suzu_render_scene_canvas_set_backdrop
  float text_grid;         // 大于 0 时平台先把每个字画成这么多格高，再按字号放大，用什么字体都一样
  float hdr;               // 大于 0 时高光可以超过白色，见 suzu_render_scene_canvas_set_headroom
} SuzuRenderSceneInfo;
int suzu_render_scene_info(const SuzuRenderScene* scene, SuzuRenderSceneInfo* out_info);

// 把主题指定的文字颜色写进配色，没有指定的不动。写入 text、hl_fg、preedit、label、comment、marker、badge
// 主题要求的间距比配置里的大时，也一并放大
int suzu_render_scene_text_colors(const SuzuRenderScene* scene, SuzuRenderBuildConfig* config);

typedef struct SuzuRenderSceneAdjust {
  uint32_t struct_size;
  float light;   // 倍数，1 为主题原样
  float shadow;
  float speed;   // 0 为静止
  uint8_t recolor;
  uint8_t reserved0[3];
  SuzuRenderRgba panel;  // recolor 时替换底板色与选中色
  SuzuRenderRgba selected;
} SuzuRenderSceneAdjust;
// 返回调整过的新主题，原主题不变
SuzuRenderScene* suzu_render_scene_adjust(const SuzuRenderScene* scene, const SuzuRenderSceneAdjust* adjust);

// 复制 session 当前的排版结果，之后 session 可以继续排下一次
SuzuRenderList* suzu_render_list_copy(const SuzuRenderSession* session);
// 只有一块底板的提示框，见 RenderSession::BuildNotice
SuzuRenderList* suzu_render_list_notice(int32_t width_px, int32_t height_px, float radius_px, int as_selected);
void suzu_render_list_destroy(SuzuRenderList* list);

SuzuRenderSceneCanvas* suzu_render_scene_canvas_create(void);
void suzu_render_scene_canvas_destroy(SuzuRenderSceneCanvas* canvas);
// 平台在底板后面垫好了模糊的背景，之后画的底板按主题变透。默认为 0：底板保持不透
void suzu_render_scene_canvas_set_backdrop(SuzuRenderSceneCanvas* canvas, int ready);
// 屏幕现在最亮能到白色的几倍，默认为 1。大于 1 时 hdr 打开的主题把成图放在 extended_rgba 里，
// 平台看 peak 决定什么时候用：光不比白色亮就不必设。给出去的图不超过这个倍数，另有 2.5 的上限。截图、缩略图、导出都不要设
void suzu_render_scene_canvas_set_headroom(SuzuRenderSceneCanvas* canvas, float headroom);
// 系统要求减少动态效果时设为 1，换选过渡直接到位。默认为 0
void suzu_render_scene_canvas_set_reduced_motion(SuzuRenderSceneCanvas* canvas, int reduced);
// 候选窗收起后调用：下一次弹出时不从上次的选中处滑过来。30 秒内再弹出，部件接着上次的状态，更久才重新演“出现”。
// now 为收起的时刻，与画每一帧时给的时间同一个起点
void suzu_render_scene_canvas_restart(SuzuRenderSceneCanvas* canvas, double now);
// 编辑主题时试看部件的动作：event 为 0 出现、1 换选、2 翻页、3 打字（只有状态机看），从下一次画起演
void suzu_render_scene_canvas_play(SuzuRenderSceneCanvas* canvas, int event);
// 编辑主题时让一个部件停在它的第 state 个状态，-1 为放开。part_kind 为 0 模型、1 贴图、2 光斑、3 光环、4 灯光，part_index 是它在主题文件列表里的序号
void suzu_render_scene_canvas_hold_state(SuzuRenderSceneCanvas* canvas, int part_kind, int part_index, int state);
// 主题的 takes_text 不为 0 时，把整块文字交给场景，平台自己不再画。两张图都是预乘 BGRA，大小相同，四周比排版画布多 margin 像素。
// dry 里所有候选都用没选中的颜色，wet 里都用选中的颜色，场景按液面逐像素取用。内容会复制，之后每一帧都用它；传空指针清除
int suzu_render_scene_canvas_set_text(SuzuRenderSceneCanvas* canvas, const uint8_t* dry, const uint8_t* wet,
                                      int32_t width, int32_t height, int32_t stride, int32_t margin);

// 分几个线程画一帧，1（默认）为只用调用 draw 的那个。画出来的每个像素都一样；出图更快，但不省电，只在放大编辑这类大图上用
void suzu_render_scene_canvas_set_threads(SuzuRenderSceneCanvas* canvas, int32_t threads);
// 编辑主题时设为 1：图的四周多留一些，部件小幅挪动时大小不变，不必整张重画。默认为 0
void suzu_render_scene_canvas_set_roomy(SuzuRenderSceneCanvas* canvas, int roomy);
// 下一次 draw 只重画 view 里的一块，原点同排版画布、单位为像素，其余留着上一帧的样子；返回的图大小不变。
// 只管一次，传空指针取消。图的大小变了、像素化或像素装置的主题会自动画整张
void suzu_render_scene_canvas_set_view(SuzuRenderSceneCanvas* canvas, const SuzuRenderRectF* view);

typedef struct SuzuRenderSceneImage {
  uint32_t struct_size;
  int32_t width;
  int32_t height;
  int32_t origin_x;  // 排版画布的原点在这张图里的位置
  int32_t origin_y;
  uint8_t clipped;   // 外圈放不下 max_pixels，被裁掉一些
  uint8_t settling;  // 换选过渡仍在进行，到位前需继续定时重画
  uint8_t reserved0[2];
  const uint8_t* pbgra;  // sRGB 预乘 BGRA，行间无空隙；下一次绘制或销毁 canvas 之前有效
  size_t pbgra_size;
  SuzuRenderRectF solid;  // 不该压住光标的范围，不含光晕，原点同排版画布。与候选框一样大时为空
  float peak;             // 光最亮到白色的几倍（压缩之前）。大于 1 时值得向系统要扩展范围。没打开 hdr 的主题为 0
  const uint16_t* extended_rgba;  // 不为空时代替 pbgra：预乘 RGBA，半精度，sRGB 曲线延伸到 1 以上。寿命同 pbgra
  size_t extended_size;   // 字节数
} SuzuRenderSceneImage;
// 画一帧。max_pixels 为 0 时不限大小
int suzu_render_scene_draw(SuzuRenderSceneCanvas* canvas,
                           const SuzuRenderList* list,
                           const SuzuRenderScene* scene,
                           float dpi_scale,
                           double elapsed_s,
                           size_t max_pixels,
                           SuzuRenderSceneImage* out_image);

// 这条指令已由场景画掉，平台应跳过
int suzu_render_scene_consumes(const SuzuRenderCommand* command);
// 文字与标记画之前要上移的像素数
float suzu_render_scene_text_lift(const SuzuRenderScene* scene, int selected, float dpi_scale);

// ---- 分段描边 ----

typedef struct SuzuRenderSegmentedStroke {
  uint32_t struct_size;
  SuzuRenderRectF rect;  // 描边贴着它的内侧
  float corner;
  uint8_t chamfer;
  uint8_t round_caps;
  uint8_t own_radii;  // 非 0：四个角用 radii，不用 corner
  uint8_t reserved0;
  float sides[4];    // 上、右、下、左的粗细，与 rect 同一单位
  float corners[4];  // 左上、右上、右下、左下
  float spans[4];    // 每条边占多长，0 到 1
  float radii[4];    // 左上、右上、右下、左下的圆角
} SuzuRenderSegmentedStroke;

typedef struct SuzuRenderPathPoint {
  float x;
  float y;
  int32_t start;  // 非 0：另起一条折线。每条都要闭合
} SuzuRenderPathPoint;
// 写出描边的轮廓，填充后就是描边。返回点数；capacity 为 0 时只查数量
size_t suzu_render_segmented_stroke(const SuzuRenderSegmentedStroke* stroke, SuzuRenderPathPoint* out_points, size_t capacity);

// ---- 文字的样式 ----
//
// 含义见 text_style.h。长度是 96 DPI 像素，颜色的不透明度为 0 就是没有这一种

typedef struct SuzuRenderRamp {
  int32_t count;  // 0 为没有
  SuzuRenderRgba colors[4];
  float stops[4];
} SuzuRenderRamp;
// 读 "#FF0000@0,#0000FF@1"。写错时返回 0，out 清空
int suzu_render_parse_ramp(const char* text_utf8, SuzuRenderRamp* out);

typedef struct SuzuRenderTextShadow {
  SuzuRenderRgba color;
  float x;
  float y;
  float blur;
} SuzuRenderTextShadow;

typedef struct SuzuRenderTextGlow {
  SuzuRenderRgba color;
  float size;
  float strength;
} SuzuRenderTextGlow;

typedef struct SuzuRenderTextStyle {
  uint32_t struct_size;
  uint8_t fill;       // 0=纯色, 1=线性渐变, 2=径向渐变, 3=图片
  uint8_t edge_side;  // 0=外侧, 1=居中, 2=内侧
  uint8_t reserved0[2];
  SuzuRenderRamp fill_ramp;
  float fill_angle;
  SuzuRenderRgba edge_color;
  float edge_width;
  float edge_angle;
  SuzuRenderRamp edge_ramp;
  SuzuRenderTextShadow shadow;
  SuzuRenderTextShadow inner_shadow;
  SuzuRenderTextGlow glow;
  SuzuRenderTextGlow inner_glow;
  float blur;
} SuzuRenderTextStyle;

// 0：和直接写字一样；1：在字的外面加东西，字照常写；2：字本身也由 suzu_render_paint_text 画
int suzu_render_text_style_kind(const SuzuRenderTextStyle* style);

typedef struct SuzuRenderTextRun {
  SuzuRenderRectF box;  // 一段文字占的地方，渐变和图片按它铺开
  SuzuRenderRgba color;
} SuzuRenderTextRun;

// text 是同一种样式的几段字用白色画成的图。image 可以为空。投影和发光叠到 back，描边和字叠到 front。
// 四张图都是预乘 BGRA，行间无空隙；text、back、front 同样大小。成功返回 1
int suzu_render_paint_text(const uint8_t* text, int32_t width, int32_t height,
                           const SuzuRenderTextRun* runs, size_t run_count,
                           const SuzuRenderTextStyle* style,
                           const uint8_t* image, int32_t image_width, int32_t image_height,
                           float scale, uint8_t* back, uint8_t* front);

// ---- 编辑器 ----

typedef struct SuzuRenderHitRegion {
  int32_t kind;  // suzu::render::HitKind
  int32_t selected;
  SuzuRenderRectF rect;  // 坐标与指令相同，未计入 text_lift
} SuzuRenderHitRegion;
// 按绘制顺序写出可点选的区域，返回总数；capacity 为 0 时只查数量
size_t suzu_render_list_hit_regions(const SuzuRenderList* list, SuzuRenderHitRegion* out_regions, size_t capacity);

typedef struct SuzuRenderScenePart {
  int32_t kind;    // suzu::render::ScenePartKind
  int32_t index;   // 在主题文件对应列表里的序号
  int32_t behind;  // 画在底板后面
  float x;         // 静止时的中心
  float y;
  float half_w;    // 灯光为 0
  float half_h;
  float tilt;      // 仅光环，弧度
  float stroke;    // 仅光环
  SuzuRenderRectF anchor;  // position 的比例相对这个矩形
} SuzuRenderScenePart;
// 约定同上，从下到上，不含隐藏的部件
size_t suzu_render_scene_parts(const SuzuRenderList* list,
                               const SuzuRenderScene* scene,
                               float dpi_scale,
                               SuzuRenderScenePart* out_parts,
                               size_t capacity);

// 检查 .glb 能否用作场景模型。能用返回 1，否则返回 0 并写出原因
int suzu_render_check_model(const uint8_t* data, size_t size, char* out_error, size_t error_capacity);

// 场景只写 "refract": {} 时，这个模型按什么透光。取值同场景的 refract；各部分不同时取第一处透光的
typedef struct SuzuRenderModelGlass {
  int32_t transmits;  // 文件里有透光的材质
  float amount;
  float ior;
  float dispersion;
  float density;
  uint8_t tint[3];
  uint8_t textured;  // 文件里有贴图，场景的这个模型要写 "texture"
} SuzuRenderModelGlass;

// 读 .glb 的透光属性。文件能用返回 1，否则返回 0
int suzu_render_model_glass(const uint8_t* data, size_t size, SuzuRenderModelGlass* out);

#ifdef __cplusplus
}
#endif
