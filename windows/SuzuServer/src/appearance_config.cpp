#include "appearance_config.h"

#include <algorithm>

#include <suzu/win/transport/pipe_endpoint.h>

#include "suzu/appearance/appearance.h"

namespace suzu::win::tip {

const char* FramePieceKey(FramePiece piece) noexcept {
  switch (piece) {
    case FramePiece::kTopLeft: return "top_left";
    case FramePiece::kTop: return "top";
    case FramePiece::kTopRight: return "top_right";
    case FramePiece::kLeft: return "left";
    case FramePiece::kRight: return "right";
    case FramePiece::kBottomLeft: return "bottom_left";
    case FramePiece::kBottom: return "bottom";
    case FramePiece::kBottomRight: return "bottom_right";
  }
  return "";
}

bool IsCornerPiece(FramePiece piece) noexcept {
  return piece == FramePiece::kTopLeft || piece == FramePiece::kTopRight ||
         piece == FramePiece::kBottomLeft || piece == FramePiece::kBottomRight;
}

void AppearanceConfig::BorderInsets(float& top, float& right, float& bottom,
                                    float& left) const noexcept {
  if (border_per_side) {
    top = border_top;
    right = border_right;
    bottom = border_bottom;
    left = border_left;
  } else {
    top = right = bottom = left = border_width;
  }
}

bool AppearanceConfig::HasBorder() const noexcept {
  if (border_segmented) return border_segments.Visible();
  float t = 0, r = 0, b = 0, l = 0;
  BorderInsets(t, r, b, l);
  return std::max(std::max(t, r), std::max(b, l)) > 0.0f;
}

bool AppearanceConfig::HasFrame() const noexcept {
  if (!frame_pieces_mode) return !frame_image.empty();
  for (const std::string& p : frame_pieces) {
    if (!p.empty()) return true;
  }
  return false;
}

int AppearanceConfig::HighlightWeight() const noexcept {
  if (highlight_font_weight > 0) return highlight_font_weight;
  return bold_highlight ? std::max(600, font_weight) : font_weight;
}

int AppearanceConfig::LabelWeight() const noexcept {
  return label_font_weight > 0 ? label_font_weight : font_weight;
}

bool ParseHexColor(std::string_view s, uint32_t& out) noexcept {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return false;
  uint32_t v = 0;
  for (size_t i = 1; i < s.size(); ++i) {
    const char c = s[i];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
    else return false;
  }
  out = s.size() == 7 ? ((v << 8) | 0xFFu) : v;
  return true;
}

bool ParseAppearanceJson(const std::string& json, AppearanceConfig& cfg) {
  suzu::appearance::Flat f;
  if (!f.Load(json)) return false;
  const auto num = [&](const std::string& key) { return static_cast<float>(f.Number(key)); };
  const auto whole = [&](const std::string& key) { return static_cast<int>(f.Number(key)); };
  // 取值已整理过，颜色只有写法正确的和空串（没有设置）两种
  const auto color = [&](const std::string& key, uint32_t& dst) { return ParseHexColor(f.Text(key), dst); };
  const auto shadow = [&](const std::string& prefix, ShadowStyle& dst) {
    color(prefix + "_color", dst.color);
    dst.spread = num(prefix + "_spread");
    dst.radius = num(prefix + "_radius");
    dst.offset_x = num(prefix + "_offset_x");
    dst.offset_y = num(prefix + "_offset_y");
  };
  const auto edge = [&](const std::string& key) { return f.Text(key) == "stretch" ? FrameEdge::kStretch : FrameEdge::kTile; };

  cfg.vertical = f.Text("layout") == "vertical";
  cfg.show_preedit = f.Flag("show_preedit");
  cfg.show_comment = f.Flag("show_comment");
  cfg.show_comment_text = f.Flag("show_comment_text");
  cfg.show_model_badge = f.Flag("show_model_badge");
  const std::string theme = f.Text("theme");
  cfg.theme = theme == "light"    ? ThemeMode::kLight
              : theme == "dark"   ? ThemeMode::kDark
              : theme == "custom" ? ThemeMode::kCustom
                                  : ThemeMode::kSystem;
  if (std::wstring w; transport::Utf8ToWide(f.Text("font_family"), w)) cfg.font_family = w;
  cfg.font_size = num("font_size");
  cfg.label_font_size = num("label_font_size");
  cfg.corner_radius = num("corner_radius");
  cfg.item_height = num("item_height");
  cfg.item_padding_x = num("item_padding_x");
  cfg.item_spacing = num("item_spacing");
  cfg.panel_padding_x = num("panel_padding_x");
  cfg.panel_padding_y = num("panel_padding_y");
  cfg.bold_highlight = f.Flag("bold_highlight");
  cfg.font_weight = whole("font_weight");
  cfg.highlight_font_weight = whole("highlight_font_weight");
  cfg.label_font_weight = whole("label_font_weight");
  cfg.show_pagination = f.Flag("show_pagination");
  cfg.pager_font_size = num("pager_font_size");
  cfg.pager_font_weight = whole("pager_font_weight");
  cfg.pager_spacing = num("pager_spacing");
  cfg.has_pager_color = color("color_pager", cfg.pager_color);
  cfg.show_ai_badge = f.Flag("show_ai_badge");
  cfg.has_ai_badge_color = color("color_ai_badge", cfg.ai_badge_color);
  color("color_panel_bg", cfg.panel_bg);
  color("color_highlight_bg", cfg.highlight_bg);
  color("color_text", cfg.text);
  color("color_highlight_text", cfg.highlight_text);
  color("color_label", cfg.label);
  color("color_comment", cfg.comment);

  color("border_color", cfg.border_color);
  cfg.border_width = num("border_width");
  cfg.border_per_side = f.Flag("border_per_side");
  cfg.border_top = num("border_top");
  cfg.border_right = num("border_right");
  cfg.border_bottom = num("border_bottom");
  cfg.border_left = num("border_left");
  const auto segments = [&](const std::string& prefix, suzu::render::SegmentedStroke& dst) {
    constexpr const char* sides[] = {"top", "right", "bottom", "left"};
    constexpr const char* corners[] = {"top_left", "top_right", "bottom_right", "bottom_left"};
    for (size_t i = 0; i < 4; ++i) {
      dst.sides[i] = num(prefix + sides[i]);
      dst.corners[i] = num(prefix + "corner_" + corners[i]);
      dst.spans[i] = num(prefix + "span_" + sides[i]);
    }
    dst.round = f.Flag(prefix + "round_caps");
    return f.Flag(prefix + "segmented");
  };
  cfg.border_segmented = segments("border_", cfg.border_segments);
  color("highlight_border_color", cfg.highlight_border_color);
  if (!segments("highlight_border_", cfg.highlight_border)) {
    cfg.highlight_border.sides.fill(num("highlight_border_width"));
    cfg.highlight_border.corners.fill(num("highlight_border_width"));
  }

  const std::string shadow_mode = f.Text("shadow_mode");
  cfg.shadow_mode = shadow_mode == "custom" ? ShadowMode::kCustom
                    : shadow_mode == "none" ? ShadowMode::kNone
                                            : ShadowMode::kSystem;
  shadow("shadow", cfg.shadow);
  cfg.highlight_shadow = f.Flag("highlight_shadow");
  shadow("highlight_shadow", cfg.hl_shadow);
  cfg.badge_scale = num("badge_scale");
  cfg.badge_offset_x = num("badge_offset_x");
  cfg.badge_offset_y = num("badge_offset_y");
  cfg.badge_stroke = num("badge_stroke");

  suzu::render::Appearance& own = cfg.own;
  own.label_offset_x = num("label_offset_x");
  own.label_offset_y = num("label_offset_y");
  own.text_offset_x = num("text_offset_x");
  own.text_offset_y = num("text_offset_y");
  own.comment_offset_x = num("comment_offset_x");
  own.comment_offset_y = num("comment_offset_y");
  own.badge_shift_x = num("badge_shift_x");
  own.preedit_offset_x = num("preedit_offset_x");
  own.preedit_offset_y = num("preedit_offset_y");
  own.ai_badge_offset_x = num("ai_badge_offset_x");
  own.ai_badge_offset_y = num("ai_badge_offset_y");
  own.pager_offset_x = num("pager_offset_x");
  own.pager_offset_y = num("pager_offset_y");
  own.highlight_font_size = num("highlight_font_size");
  own.comment_font_size = num("comment_font_size");
  own.preedit_font_size = num("preedit_font_size");
  own.ai_badge_font_size = num("ai_badge_font_size");
  own.item_padding_left = num("item_padding_left");
  own.item_padding_right = num("item_padding_right");
  own.preedit_height = num("preedit_height");
  own.preedit_padding_x = num("preedit_padding_x");
  own.padding_left = num("panel_padding_left");
  own.padding_top = num("panel_padding_top");
  own.padding_right = num("panel_padding_right");
  own.padding_bottom = num("panel_padding_bottom");
  own.preedit_gap = num("preedit_spacing");
  own.line_gap = num("line_spacing");
  own.ai_badge_gap = num("ai_badge_spacing");
  own.hl_corner_radius = num("highlight_corner_radius");
  own.hl_height = num("highlight_height");
  own.min_width = num("panel_min_width");
  own.max_width = num("panel_max_width");
  own.comment_weight = whole("comment_font_weight");
  own.preedit_weight = whole("preedit_font_weight");
  own.ai_badge_weight = whole("ai_badge_font_weight");
  if (num("label_spacing") >= 0.0f) own.label_gap = num("label_spacing");
  if (num("comment_spacing") >= 0.0f) own.comment_gap = num("comment_spacing");
  const auto own_color = [&](const std::string& key, std::optional<suzu::render::Rgba>& dst) {
    if (uint32_t c = 0; color(key, c)) dst = suzu::render::Rgba::FromHexRgba(c);
  };
  own_color("color_highlight_label", own.palette.hl_label);
  own_color("color_highlight_comment", own.palette.hl_comment);
  own_color("color_highlight_marker", own.palette.hl_marker);
  cfg.has_marker_color = color("color_marker", cfg.marker_color);
  cfg.has_preedit_color = color("color_preedit", cfg.preedit_color);
  cfg.has_disabled_pager_color = color("color_disabled_pager", cfg.disabled_pager_color);
  if (f.Text("label_color_from") == "text") cfg.label = cfg.text;
  if (f.Text("comment_color_from") == "text") cfg.comment = cfg.text;

  // 发光：选中跟随平时，序号、注释、标记跟随同状态的候选文字，箭头没设就是不发光。颜色写 none 是明确不要
  struct Glow { std::string color; float size = 0.0f, strength = -1.0f; };
  const auto glow = [&](const std::string& name, const Glow& from) {
    const std::string hex = f.Text(name + "_glow_color");
    if (hex == "none") return Glow{};
    const float size = num(name + "_glow_size"), strength = num(name + "_glow_strength");
    return Glow{hex.empty() ? from.color : hex, size > 0.0f ? size : from.size, strength >= 0.0f ? strength : from.strength};
  };
  const auto set_glow = [&](GlowText text, const Glow& normal, const Glow& active) {
    const Glow* both[] = {&normal, &active};
    for (size_t i = 0; i < 2; ++i) {
      TextGlow& to = cfg.glows[static_cast<size_t>(text)][i];
      to.on = ParseHexColor(both[i]->color, to.color);
      if (both[i]->size > 0.0f) to.size = both[i]->size;
      if (both[i]->strength >= 0.0f) to.strength = both[i]->strength;
    }
  };
  const Glow text_glow = glow("text", {}), lit_glow = glow("highlight_text", text_glow);
  set_glow(GlowText::kText, text_glow, lit_glow);
  set_glow(GlowText::kLabel, glow("label", text_glow), glow("highlight_label", lit_glow));
  set_glow(GlowText::kComment, glow("comment", text_glow), glow("highlight_comment", lit_glow));
  set_glow(GlowText::kMarker, glow("marker", text_glow), glow("highlight_marker", lit_glow));
  set_glow(GlowText::kPager, glow("pager", {}), glow("disabled_pager", {}));
  using suzu::render::TextRole;
  for (const auto& [role, key] : {std::pair{TextRole::kLabel, "label_font_family"}, {TextRole::kComment, "comment_font_family"},
                                  {TextRole::kPreedit, "preedit_font_family"}, {TextRole::kAiBadge, "ai_badge_font_family"},
                                  {TextRole::kPager, "pager_font_family"}}) {
    std::wstring w;
    if (transport::Utf8ToWide(f.Text(key), w)) cfg.role_fonts[static_cast<size_t>(role)] = w;
  }

  cfg.decorations_enabled = f.Flag("decorations_enabled");
  cfg.background_image = f.Text("background_image");
  const std::string fit = f.Text("background_fit");
  cfg.background_fit = fit == "fill"   ? SkinFit::kFill
                       : fit == "fit"  ? SkinFit::kFit
                       : fit == "tile" ? SkinFit::kTile
                                       : SkinFit::kHeight;
  color("background_mask_color", cfg.background_mask_color);
  cfg.background_mask_opacity = num("background_mask_opacity");
  cfg.background_pixelated = f.Flag("background_pixelated");
  cfg.background_align = num("background_align");
  cfg.background_repeat = f.Flag("background_repeat");
  cfg.background_scroll = f.Flag("background_scroll");
  cfg.background_scroll_speed = num("background_scroll_speed");

  cfg.widget_image = f.Text("widget_image");
  cfg.widget_pixelated = f.Flag("widget_pixelated");
  cfg.widget_flipped = f.Flag("widget_flipped");
  cfg.widget_size = num("widget_size");
  cfg.widget_anchor = num("widget_anchor");
  cfg.widget_x = num("widget_x");
  cfg.widget_y = num("widget_y");

  cfg.frame_pieces_mode = f.Text("frame_mode") == "pieces";
  cfg.frame_image = f.Text("frame_image");
  cfg.frame_slice_top = whole("frame_slice_top");
  cfg.frame_slice_right = whole("frame_slice_right");
  cfg.frame_slice_bottom = whole("frame_slice_bottom");
  cfg.frame_slice_left = whole("frame_slice_left");
  FramePart global;
  global.scale = num("frame_scale");
  global.edge = edge("frame_edge");
  global.pixelated = f.Flag("frame_pixelated");
  for (size_t i = 0; i < kFramePieceCount; ++i) {
    const std::string key = FramePieceKey(static_cast<FramePiece>(i)), p = "frame_part_" + key + "_";
    cfg.frame_pieces[i] = f.Text("frame_piece_" + key);
    cfg.frame_parts[i] = cfg.frame_pieces_mode ? FramePart{} : global;
    if (!cfg.frame_pieces_mode || cfg.frame_pieces[i].empty()) continue;
    cfg.frame_parts[i] = FramePart{num(p + "scale"), num(p + "x"), num(p + "y"), edge(p + "edge"), f.Flag(p + "pixelated")};
  }

  cfg.scene_theme = f.Text("scene_theme");
  cfg.scene_custom_colors = f.Flag("scene_custom_colors");
  cfg.scene_light = num("scene_light");
  cfg.scene_shadow = num("scene_shadow");
  cfg.scene_speed = num("scene_speed");
  cfg.render_template = f.Text("render_template");
  cfg.has_panel_gradient = color("panel_gradient_end", cfg.panel_gradient_end);
  cfg.panel_gradient_angle = num("panel_gradient_angle");
  cfg.has_highlight_gradient = color("highlight_gradient_end", cfg.highlight_gradient_end);
  cfg.highlight_gradient_angle = num("highlight_gradient_angle");
  cfg.glass_sheen = f.Flag("glass_sheen");
  return true;
}

CommentParts SplitComment(const std::wstring& comment, const AppearanceConfig& cfg) {
  CommentParts out;
  const size_t n = comment.size();
  for (size_t i = 0; i < n; ++i) {
    const wchar_t ch = comment[i];
    if (ch == 0x25C7 || ch == 0x25C8 || ch == 0x2756) {
      out.marks.push_back(ch);
      if (i + 1 < n && comment[i + 1] == 0xFE0E) out.marks.push_back(comment[++i]);
    } else {
      out.text.push_back(ch);
    }
  }
  const size_t first = out.text.find_first_not_of(L' ');
  out.text = first == std::wstring::npos
                 ? std::wstring{}
                 : out.text.substr(first, out.text.find_last_not_of(L' ') - first + 1);
  if (!cfg.show_comment || !cfg.show_comment_text) out.text.clear();
  if (!cfg.show_comment || !cfg.show_model_badge) out.marks.clear();
  return out;
}

}  // namespace suzu::win::tip
