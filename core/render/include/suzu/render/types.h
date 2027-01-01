#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace suzu::render {

struct Rgba {
  uint8_t r = 0, g = 0, b = 0, a = 255;

  static constexpr Rgba FromHexRgb(uint32_t rgb, uint8_t alpha = 255) noexcept {
    return Rgba{static_cast<uint8_t>((rgb >> 16) & 0xFF),
                static_cast<uint8_t>((rgb >> 8) & 0xFF),
                static_cast<uint8_t>(rgb & 0xFF), alpha};
  }
  static constexpr Rgba FromHexRgba(uint32_t rgba) noexcept {
    return Rgba{static_cast<uint8_t>((rgba >> 24) & 0xFF),
                static_cast<uint8_t>((rgba >> 16) & 0xFF),
                static_cast<uint8_t>((rgba >> 8) & 0xFF),
                static_cast<uint8_t>(rgba & 0xFF)};
  }
};

struct RectF {
  float left = 0, top = 0, right = 0, bottom = 0;
  float Width() const noexcept { return right - left; }
  float Height() const noexcept { return bottom - top; }
  bool Empty() const noexcept { return !(right > left && bottom > top); }
};

// 左上、右上、右下、左下的圆角
using Corners = std::array<float, 4>;
inline constexpr Corners EvenCorners(float r) noexcept { return {r, r, r, r}; }
// own 里小于 0 的角跟随 radius（像素），其余是 dp；都不超过 most
inline Corners ResolveCorners(const Corners& own, float radius, float scale, float most) noexcept {
  Corners out = EvenCorners(radius);
  for (size_t i = 0; i < 4; ++i) {
    if (own[i] >= 0.0f) out[i] = own[i] * scale;
    out[i] = out[i] < most ? out[i] : most;
  }
  return out;
}
inline bool Uneven(const Corners& c) noexcept { return c[0] != c[1] || c[1] != c[2] || c[2] != c[3]; }
inline float Largest(const Corners& c) noexcept {
  float r = c[0];
  for (const float v : c) r = v > r ? v : r;
  return r;
}

struct PixelRect {
  int x = 0, y = 0, w = 0, h = 0;
};

enum class LayoutOrientation : uint8_t {
  kHorizontal = 0,
  kVertical = 1,
};

enum class SkinFit : uint8_t {
  kFill = 0,
  kFit = 1,
  kHeight = 2,
};

enum class FrameEdge : uint8_t {
  kTile = 0,
  kStretch = 1,
};

enum class FramePiece : uint8_t {
  kTopLeft = 0,
  kTop = 1,
  kTopRight = 2,
  kLeft = 3,
  kRight = 4,
  kBottomLeft = 5,
  kBottom = 6,
  kBottomRight = 7,
};

constexpr size_t kFramePieceCount = 8;

struct FramePart {
  uint32_t asset_id = 0;
  int img_w = 0;
  int img_h = 0;
  float scale = 1.0f;
  float x = 0.0f;
  float y = 0.0f;
  FrameEdge edge = FrameEdge::kTile;
  bool pixelated = false;
};

enum class ShadowMode : uint8_t {
  kNone = 0,
  kSystem = 1,
  kCustom = 2,
};

struct ShadowStyle {
  float radius = 10.0f;
  float spread = 0.0f;
  float offset_x = 0.0f;
  float offset_y = 4.0f;
  Rgba color{0, 0, 0, 48};
};

struct Palette {
  Rgba bg{250, 248, 244, 255};
  Rgba border{214, 211, 204, 255};
  Rgba text{28, 30, 36, 255};
  Rgba preedit{68, 74, 86, 255};
  Rgba label{110, 128, 172, 255};
  Rgba comment{124, 132, 148, 255};
  Rgba hl_bg{92, 133, 214, 255};
  Rgba hl_fg{255, 255, 255, 255};
  Rgba marker{110, 128, 172, 255};
  Rgba badge{110, 128, 172, 255};
  std::optional<Rgba> pager;   // 翻页箭头，没有值时同 label
  std::optional<Rgba> hl_label, hl_comment, hl_marker;   // 选中候选的序号、注释、标记，没有值时按 hl_fg
};

inline constexpr float kMostCorner = 40.0f;  // 圆角最多多大，dp

struct Appearance {
  LayoutOrientation orientation = LayoutOrientation::kHorizontal;
  float font_size = 16.0f;
  float label_font_size = 14.0f;
  int font_weight = 400;
  int label_weight = 400;
  int highlight_weight = 400;
  float corner_radius = 10.0f;
  Corners corners = EvenCorners(-1.0f);     // 单独设的角（dp），小于 0 的跟随 corner_radius
  float padding_x = 12.0f;
  float padding_y = 8.0f;
  float item_gap = 12.0f;
  float row_gap = 6.0f;
  float item_padding_x = 12.0f;  // 候选格子左右留白之和（每侧一半）
  float item_height = 0.0f;      // 单格最小高度（dp），<=0 时按内容自适应
  float label_gap = 4.0f;        // 序号与候选文字间距（dp）
  float min_width = 0.0f;        // 面板最小宽（dp），<=0 不限
  float max_width = 0.0f;        // 面板最大宽（dp），<=0 不限；横排超出时自动换行
  bool show_preedit = false;
  bool show_comment = true;
  bool show_comment_text = true;
  bool show_model_badge = true;
  bool show_ai_badge = true;
  bool show_pager = true;
  bool vertical_pager_inline = false;  // 竖排翻页器贴在最后一行右侧
  std::string pager_prev = "<";
  std::string pager_next = ">";
  float badge_scale = 1.0f;
  float badge_offset_x = 0.0f;
  float badge_offset_y = 0.0f;
  // 各种文字画出来时的平移（dp），x 向右、y 向上为正。不影响格子和候选框的大小
  float label_offset_x = 0.0f;
  float label_offset_y = 0.0f;
  float text_offset_x = 0.0f;
  float text_offset_y = 0.0f;
  float comment_offset_x = 0.0f;
  float comment_offset_y = 0.0f;
  float badge_shift_x = 0.0f;       // AI 标记的平移；badge_offset_x 是它与前一项的间距，badge_offset_y 是上下平移
  float preedit_offset_x = 0.0f;
  float preedit_offset_y = 0.0f;
  float ai_badge_offset_x = 0.0f;
  float ai_badge_offset_y = 0.0f;
  float pager_offset_x = 0.0f;
  float pager_offset_y = 0.0f;
  // 字号、字重不大于 0 时跟随：选中文字、拼音行、AI 状态同候选文字，注释字重同候选文字
  float highlight_font_size = 0.0f;
  int comment_weight = 0;
  float preedit_font_size = 0.0f;
  int preedit_weight = 0;
  float ai_badge_font_size = 0.0f;
  int ai_badge_weight = 0;
  // 小于 0 时跟随：候选框四边的留白按 padding_x、padding_y，格子两侧按 item_padding_x 的一半，拼音行和换行的间距按 row_gap
  float padding_left = -1.0f;
  float padding_top = -1.0f;
  float padding_right = -1.0f;
  float padding_bottom = -1.0f;
  float item_padding_left = -1.0f;
  float item_padding_right = -1.0f;
  float preedit_gap = -1.0f;
  float line_gap = -1.0f;
  float ai_badge_gap = -1.0f;       // AI 状态与拼音行文字至少隔多少，跟随时 12 dp
  float hl_corner_radius = -1.0f;   // 选中项的圆角，跟随时同候选框
  Corners hl_corners = EvenCorners(-1.0f);  // 选中项单独设的角，小于 0 的跟随 hl_corner_radius
  bool show_highlight = true;       // 不画选中项的底板，文字照旧
  float hl_height = 0.0f;           // 选中项画多高，在格子里居中，不大于 0 时与格子同高；比行高时行跟着撑高
  ShadowMode shadow_mode = ShadowMode::kSystem;
  ShadowStyle shadow{};
  bool highlight_shadow = false;
  ShadowStyle hl_shadow{};
  float border_width = 1.0f;
  Palette palette{};

  // 背景图（background_asset_id != 0 时生效）
  bool decorations_enabled = true;
  uint32_t background_asset_id = 0;
  int background_img_w = 0;
  int background_img_h = 0;
  SkinFit background_fit = SkinFit::kFill;
  float background_align = 0.5f;
  bool background_repeat = false;
  bool background_scroll = false;
  float background_scroll_speed = 0.0f;
  bool background_pixelated = false;
  Rgba background_mask_color{0, 0, 0, 0};

  // 九宫格花边（每块 asset_id != 0 时生效）
  std::array<FramePart, kFramePieceCount> frame_parts{};

  // 挂件（widget_asset_id != 0 时生效）
  uint32_t widget_asset_id = 0;
  int widget_img_w = 0;
  int widget_img_h = 0;
  float widget_height = 48.0f;
  float widget_anchor = 1.0f;
  float widget_x = 0.0f;
  float widget_y = -6.0f;
  bool widget_flipped = false;
  bool widget_pixelated = false;

  // 自定义 AI 标志（与 Rime llm_rerank/badge 对应）
  std::vector<std::string> custom_marks;
  float custom_mark_scale = 1.0f;   // 自定义标志按文字画，字号是注释字号的多少倍

  // ---- 平台排版口径。默认值即 Windows 的规则，Mac 候选窗用它们保持原来的样子 ----
  std::string label_suffix = ".";
  float label_rise = 0.0f;          // 序号比候选文字的基线高多少（dp）
  float comment_font_size = 0.0f;   // <=0 时为候选字号的 0.75 倍
  float comment_gap = 4.0f;         // 候选文字与注释的间距（dp）
  float secondary_opacity = 1.0f;   // 选中候选的序号与注释相对高亮文字的不透明度
  float preedit_height = 0.0f;      // 大于 0 时拼音行固定这么高（dp）
  float preedit_padding_x = -1.0f;  // 拼音行单侧留白（dp），<0 时与候选格子相同
  float min_height = 0.0f;          // 面板最小高（dp），<=0 不限
  float pager_cell_width = 0.0f;    // 大于 0 时翻页符号各占固定宽度的一格（dp），靠面板右侧
  float pager_spacing = 2.0f;       // 两个固定宽度的翻页格之间的距离（dp）
  float pager_font_size = 0.0f;     // 翻页符号的字号，<=0 时同序号
  int pager_weight = 0;             // 翻页符号的字重，<=0 时同序号
  float pager_lift = 0.0f;          // 翻页符号比行内居中的位置高多少（dp）
  float scroll_x = 0.0f;            // overflow_scroll 时列表向左滚过的距离（dp）
  bool preedit_below = false;       // 拼音行放在候选下面
  bool subpixel = false;            // 文字与格子不对齐到整像素，每格宽度按 dp 取整
  bool comment_verbatim = false;    // 注释原样作为一段文字，不拆出推理标识
  float card_compact = 0.0f;        // [0, 1]：横排卡片右侧与序号等宽的留空去掉多少
  bool item_height_fixed = false;   // 格子高度恒为 item_height，文字更高也不撑开，只有选中底板更高时跟着它
  bool overflow_scroll = false;     // 横排放不下时不换行，由平台滚动显示
};

struct CandidateItem {
  std::string label;
  std::string text;
  std::string comment;
};

struct CandidateSnapshot {
  std::string preedit;
  std::string ai_badge;
  std::vector<CandidateItem> candidates;
  int highlighted = 0;
  int page_no = 0;
  bool is_last_page = true;
  bool dark_mode = false;
  double elapsed_s = 0.0;
};

}  // namespace suzu::render
