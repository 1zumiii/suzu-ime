#pragma once

// 候选框外观（suzu_appearance.json）的解析，不依赖窗口和绘制，单测直接用。
// 字段约定见 core/render/src/appearance/README.md。

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "suzu/render/display_list.h"
#include "suzu/render/stroke.h"
#include "suzu/render/text_style.h"
#include "suzu/render/types.h"

namespace suzu::win::tip {

enum class ThemeMode { kSystem, kLight, kDark, kCustom };
enum class ShadowMode { kSystem, kCustom, kNone };
// 背景图：按高度裁切、铺满、完整显示、平铺
enum class SkinFit { kHeight, kFill, kFit, kTile };
enum class FrameEdge { kTile, kStretch };
// 八块边缘装饰，顺序与 Mac 的 FramePiece 相同
enum class FramePiece { kTopLeft, kTop, kTopRight, kLeft, kRight, kBottomLeft, kBottom, kBottomRight };
constexpr int kFramePieceCount = 8;

// 外观文件里的位置名，如 "top_left"
const char* FramePieceKey(FramePiece piece) noexcept;
bool IsCornerPiece(FramePiece piece) noexcept;

// 阴影：颜色 0xRRGGBBAA，其余单位是 96 DPI 像素，offset_y 正值向下
struct ShadowStyle {
  uint32_t color = 0x00000059;
  float spread = 0.0f;
  float radius = 8.0f;
  float offset_x = 0.0f;
  float offset_y = 3.0f;
};

// 一块边缘装饰的摆法。scale 是每个图片像素画成多少 96 DPI 像素，y 正值向上（与 Mac 一致）。
struct FramePart {
  float scale = 0.5f;
  float x = 0.0f;
  float y = 0.0f;
  FrameEdge edge = FrameEdge::kStretch;
  bool pixelated = false;
};

// suzu_appearance.json 的内容。尺寸单位是 96 DPI 下的像素，取值范围与服务端校验一致。
// 各项含义与 Mac 的 AppearanceSettings 相同：item_padding_x 是候选左右留白之和，
// corner_radius 同时用于面板和高亮块。颜色一律是 0xRRGGBBAA。
using suzu::render::TextGlow;
using suzu::render::TextStyle;
enum class GlowText { kText, kLabel, kComment, kMarker, kPager };

struct AppearanceConfig {
  bool vertical = false;
  float font_size = 16.0f;
  bool show_preedit = false;      // 第一行（输入码与 AI 标识）；宿主里的组字照常显示
  bool show_comment = true;       // 注释总开关：关掉时文字和推理标识都不显示
  bool show_comment_text = true;  // 候选后的文字注释（拼音等）
  bool show_model_badge = true;   // 候选后的推理标识 ◇ ◈ ❖
  ThemeMode theme = ThemeMode::kSystem;
  std::wstring font_family;   // 空：内置霞鹜新晰黑（加载不了时微软雅黑 UI）
  float label_font_size = 16.0f;
  bool bold_highlight = false;
  // 字重，含义同 CSS font-weight（100～900，400 常规，700 粗体），实际落到字体有的最近一档。
  // 高亮词与序号取 0 表示跟随：高亮按旧开关 bold_highlight（开时至少 600），序号跟候选文字。
  int font_weight = 400;
  int highlight_font_weight = 0;
  int label_font_weight = 0;
  float corner_radius = 6.0f;
  float item_height = 24.0f;
  float item_padding_x = 8.0f;
  float item_spacing = 6.0f;
  float panel_padding_x = 8.0f;
  float panel_padding_y = 7.0f;
  bool show_pagination = true;
  // 翻页箭头。没有单独设置时（字号、字重 0，间距 -1，没有颜色）跟随序号，间距按箭头本身的宽度留
  float pager_font_size = 0.0f;
  int pager_font_weight = 0;
  float pager_spacing = -1.0f;
  float pager_gap = -1.0f;   // 两个箭头看得见的边之间的距离，设了就不看 pager_spacing
  bool has_pager_color = false;
  uint32_t pager_color = 0;
  bool show_ai_badge = true;
  bool has_ai_badge_color = false;
  uint32_t ai_badge_color = 0;
  // theme 为 kCustom 时使用的颜色
  uint32_t panel_bg = 0xFCFCFDFF;
  uint32_t highlight_bg = 0xE0EEFFFF;
  uint32_t text = 0x1F2937FF;
  uint32_t highlight_text = 0x0F4C9CFF;
  uint32_t label = 0x1F2937FF;
  uint32_t comment = 0x6B7280FF;

  // 描边：粗细为 0 不画
  uint32_t border_color = 0xC8C8CCFF;
  float border_width = 0.0f;
  bool border_per_side = false;
  float border_top = 0.0f;
  float border_right = 0.0f;
  float border_bottom = 0.0f;
  float border_left = 0.0f;
  // 四边、四角各画各的。关着时只有四边粗细，角上逐渐收细（旧样式）
  bool border_segmented = false;
  suzu::render::SegmentedStroke border_segments{};
  // 选中框的描边
  uint32_t highlight_border_color = 0x0F6CBDFF;
  suzu::render::SegmentedStroke highlight_border{};

  ShadowMode shadow_mode = ShadowMode::kSystem;
  ShadowStyle shadow{};
  bool highlight_shadow = false;
  ShadowStyle hl_shadow{0x00000040, 0.0f, 3.0f, 0.0f, 1.0f};

  // AI 标志：大小倍数（中心高度不变）、标志前多留的距离、上移的距离
  float badge_scale = 1.0f;
  float badge_offset_x = 0.0f;
  float badge_offset_y = 0.0f;
  float badge_stroke = 1.0f;   // 线宽，相对默认的倍数

  // 每种文字和容器单独设的基础属性，直接用排版的字段，默认都是跟随。只看 ParseAppearanceJson 里填的那些
  suzu::render::Appearance own{};
  std::array<std::wstring, 6> role_fonts;   // 按 TextRole，空为跟随 font_family
  std::array<float, 6> role_letter_spacing{};   // 字间距，96 DPI 像素
  std::array<bool, 6> role_italic{};
  bool has_marker_color = false;
  uint32_t marker_color = 0;
  bool has_preedit_color = false;
  uint32_t preedit_color = 0;
  // 文字背后的光：哪种文字、是否选中（箭头是翻不动）。跟随关系在读取时已经算好
  std::array<std::array<TextStyle, 2>, 5> styles{};
  std::array<std::array<std::string, 2>, 5> fill_images{};   // 填充用的图片，skins 目录下的文件名
  const TextStyle& Style(GlowText which, bool active) const { return styles[static_cast<size_t>(which)][active ? 1 : 0]; }
  const TextGlow& Glow(GlowText which, bool active) const { return Style(which, active).glow; }
  bool has_disabled_pager_color = false;
  uint32_t disabled_pager_color = 0;

  // 个性装饰，关闭时不画也不读图片
  bool decorations_enabled = false;
  std::string background_image;
  SkinFit background_fit = SkinFit::kHeight;
  uint32_t background_mask_color = 0x000000FF;
  float background_mask_opacity = 0.0f;
  bool background_pixelated = false;
  float background_align = 0.0f;   // 0、0.5、1
  bool background_repeat = false;
  bool background_scroll = false;
  float background_scroll_speed = 12.0f;   // 96 DPI 像素/秒

  std::string widget_image;
  bool widget_pixelated = false;
  bool widget_flipped = false;
  float widget_size = 40.0f;
  float widget_anchor = 0.0f;   // 0、0.5、1
  float widget_x = 8.0f;
  float widget_y = 0.0f;        // 挂件底边高出候选框上边的距离

  bool frame_pieces_mode = false;   // false：整张图切九宫格
  std::string frame_image;
  int frame_slice_top = 0;
  int frame_slice_right = 0;
  int frame_slice_bottom = 0;
  int frame_slice_left = 0;
  std::array<std::string, kFramePieceCount> frame_pieces;
  // 实际生效的每块摆法：整图模式下八块都取 frame_scale、frame_edge、frame_pixelated
  std::array<FramePart, kFramePieceCount> frame_parts;

  // 场景主题的文件名（不含 .json），空为普通样式。启用后底板、描边和投影由场景决定
  std::string scene_theme;
  bool scene_custom_colors = false;  // 用下面的自定义配色覆盖场景自己的颜色
  float scene_light = 1.0f;
  float scene_shadow = 1.0f;
  float scene_speed = 1.0f;

  // Render Core 实验管线字段（向后兼容，默认关闭）
  std::string render_template;      // "", "classic", "pill", "card_grid", "minimal_inline"
  bool has_panel_gradient = false;
  uint32_t panel_gradient_end = 0;
  float panel_gradient_angle = 135.0f;
  bool has_highlight_gradient = false;
  uint32_t highlight_gradient_end = 0;
  float highlight_gradient_angle = 0.0f;
  bool glass_sheen = false;

  // 上、右、下、左四边实际的描边粗细
  void BorderInsets(float& top, float& right, float& bottom, float& left) const noexcept;
  bool HasBorder() const noexcept;
  bool HasFrame() const noexcept;
  // 高亮词、序号实际用的字重（展开“跟随”）
  int HighlightWeight() const noexcept;
  int LabelWeight() const noexcept;
};

// "#RRGGBB"（不透明）或 "#RRGGBBAA" → 0xRRGGBBAA
bool ParseHexColor(std::string_view s, uint32_t& out) noexcept;

// 读一整份外观：缺的键和格式不对的键取默认值，越界的数收进范围，规则在共享外观配置里（core/render/include/suzu/appearance）。
// other_* 键是旧版留下的另一套基础样式，这里不读。
// 文件不是一个完整的 JSON 对象时返回 false（例如正被改写），调用方保留上一次的外观。
bool ParseAppearanceJson(const std::string& json, AppearanceConfig& cfg);

// 候选注释拆成文字（拼音等）与推理标识（◇ ◈ ❖，后面可跟表示“暗标”的 U+FE0E），
// 再按 show_comment（总开关）、show_comment_text、show_model_badge 去掉不显示的部分。文字去掉首尾空格，标识保持原顺序。
struct CommentParts {
  std::wstring text;
  std::wstring marks;
};
CommentParts SplitComment(const std::wstring& comment, const AppearanceConfig& cfg);

}  // namespace suzu::win::tip
