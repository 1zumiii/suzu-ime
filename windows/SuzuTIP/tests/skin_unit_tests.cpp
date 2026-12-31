// 候选框外观解析、个性装饰几何与图片异步解码的单测。只有描边会画到内存位图上。

#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <suzu/win/skin/skin_codec.h>

#include "appearance_config.h"
#include "candidate_skin.h"
#include "pixel_text.h"
#include "skin_geometry.h"

namespace {

using namespace suzu::win::tip;

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

AppearanceConfig Parse(const std::string& json) {
  AppearanceConfig cfg;
  EXPECT(ParseAppearanceJson(json, cfg));
  return cfg;
}

// 旧版服务端写出的文件照样能读，新键取默认值，外观与原来相同
void TestOldFileCompat() {
  const AppearanceConfig cfg = Parse(
      "{\"layout\":\"vertical\",\"theme\":\"custom\",\"font_family\":\"Segoe UI\","
      "\"font_size\":18,\"page_size\":5,\"label_font_size\":14,\"corner_radius\":6,"
      "\"item_height\":24,\"item_padding_x\":8,\"item_spacing\":6,\"panel_padding_x\":8,"
      "\"panel_padding_y\":7,\"show_comment\":false,\"bold_highlight\":true,"
      "\"show_pagination\":true,\"color_panel_bg\":\"#FCFCFD\",\"color_highlight_bg\":\"#E0EEFF\","
      "\"color_text\":\"#1F2937\",\"color_highlight_text\":\"#0F4C9C\",\"color_label\":\"#1F2937\","
      "\"color_comment\":\"#6B7280\"}\n");
  EXPECT(cfg.vertical);
  EXPECT(cfg.theme == ThemeMode::kCustom);
  EXPECT(cfg.font_family == L"Segoe UI");
  EXPECT(Near(cfg.font_size, 18));
  EXPECT(Near(cfg.label_font_size, 14));
  EXPECT(!cfg.show_comment);
  EXPECT(cfg.bold_highlight);
  // 旧文件没有字重：文字常规，高亮按旧开关落到 600，序号跟文字
  EXPECT(cfg.font_weight == 400);
  EXPECT(cfg.HighlightWeight() == 600);
  EXPECT(cfg.LabelWeight() == 400);
  EXPECT(cfg.panel_bg == 0xFCFCFDFFu);
  EXPECT(cfg.comment == 0x6B7280FFu);
  EXPECT(cfg.shadow_mode == ShadowMode::kSystem);
  EXPECT(!cfg.HasBorder());
  EXPECT(!cfg.highlight_shadow);
  EXPECT(Near(cfg.badge_scale, 1) && Near(cfg.badge_offset_x, 0) && Near(cfg.badge_offset_y, 0));
  EXPECT(!cfg.decorations_enabled);
  EXPECT(!cfg.HasFrame());

  const AppearanceConfig empty = Parse("{}");
  const AppearanceConfig def{};
  EXPECT(empty.font_size == def.font_size && empty.panel_padding_x == def.panel_padding_x);
  EXPECT(empty.shadow.color == 0x00000059u && Near(empty.shadow.radius, 8) &&
         Near(empty.shadow.offset_y, 3));
  EXPECT(empty.hl_shadow.color == 0x00000040u && Near(empty.hl_shadow.radius, 3) &&
         Near(empty.hl_shadow.offset_y, 1));
  EXPECT(empty.border_color == 0xC8C8CCFFu);
}

// 只认完整键名：other_*、*_source 和字符串里的同名文字都不算
// 字重：整体、高亮、序号分开；0 为跟随，越界收进范围
void TestFontWeights() {
  AppearanceConfig cfg = Parse("{\"font_weight\":300}");
  EXPECT(cfg.font_weight == 300);
  EXPECT(cfg.HighlightWeight() == 300);
  EXPECT(cfg.LabelWeight() == 300);

  cfg = Parse("{\"font_weight\":700,\"bold_highlight\":true}");
  EXPECT(cfg.HighlightWeight() == 700);   // 跟随时至少 600，整体更粗就跟整体

  cfg = Parse("{\"font_weight\":350,\"highlight_font_weight\":800,\"label_font_weight\":250,"
              "\"bold_highlight\":false}");
  EXPECT(cfg.font_weight == 350);
  EXPECT(cfg.HighlightWeight() == 800);
  EXPECT(cfg.LabelWeight() == 250);

  cfg = Parse("{\"font_weight\":5000,\"highlight_font_weight\":40,\"label_font_weight\":-3}");
  EXPECT(cfg.font_weight == 900);
  EXPECT(cfg.highlight_font_weight == 100);
  EXPECT(cfg.LabelWeight() == 900);   // -3 收到 0：跟随整体

  // 翻页箭头：没写时跟随序号，写了就用自己的
  cfg = Parse("{}");
  // 每种文字、容器的基础属性：没写时跟随，越界的收进范围
  EXPECT(cfg.own.padding_left == -1 && cfg.own.comment_font_size == 0 && cfg.own.label_gap == 4 && !cfg.own.palette.hl_label && cfg.badge_stroke == 1);
  {
    const AppearanceConfig own = Parse("{\"panel_padding_left\":0,\"comment_font_size\":3,\"label_spacing\":0,\"color_highlight_label\":\"#11223344\","
                                       "\"badge_stroke\":9,\"pager_offset_y\":-50,\"label_font_family\":\"Segoe UI\",\"panel_max_width\":10}");
    EXPECT(own.own.padding_left == 0 && own.own.comment_font_size == 8 && own.own.label_gap == 0 && own.own.palette.hl_label->a == 0x44);
    EXPECT(own.badge_stroke == 3 && own.own.pager_offset_y == -20 && own.own.max_width == 200);
    EXPECT(own.role_fonts[static_cast<size_t>(suzu::render::TextRole::kLabel)] == L"Segoe UI" && own.role_fonts[0].empty());
  }
  EXPECT(cfg.pager_font_size == 0 && cfg.pager_font_weight == 0 && cfg.pager_spacing == -1 && !cfg.has_pager_color);
  cfg = Parse("{\"pager_font_size\":3,\"pager_font_weight\":40,\"pager_spacing\":99,\"color_pager\":\"#112233\"}");
  EXPECT(cfg.pager_font_size == 8 && cfg.pager_font_weight == 100 && cfg.pager_spacing == 24);
  EXPECT(cfg.has_pager_color && cfg.pager_color == 0x112233FF);
  EXPECT(cfg.pager_gap == -1 && Parse("{\"pager_gap\":6.5}").pager_gap == 6.5f && Parse("{\"pager_gap\":99}").pager_gap == 40);

  // 发光：没设不发光；选中跟随平时，其余文字跟随同状态的候选文字，箭头不跟随，none 是明确关掉
  for (const auto& states : cfg.styles) EXPECT(!states[0].Any() && !states[1].Any());
  cfg = Parse("{\"text_glow_color\":\"#FF8800\",\"text_glow_size\":6,\"highlight_text_glow_strength\":0,\"label_glow_color\":\"none\","
              "\"highlight_comment_glow_color\":\"#00FF00\",\"color_disabled_pager\":\"#445566\",\"color_text\":\"#010203\",\"label_color_from\":\"text\"}");
  const TextGlow plain = cfg.Glow(GlowText::kText, false), lit = cfg.Glow(GlowText::kText, true);
  EXPECT(plain.on && plain.color == 0xFF8800FF && plain.size == 6 && plain.strength == 1);
  EXPECT(lit.on && lit.color == plain.color && lit.size == 6 && lit.strength == 0);
  EXPECT(!cfg.Glow(GlowText::kLabel, false).on && cfg.Glow(GlowText::kLabel, true) == lit);
  EXPECT(cfg.Glow(GlowText::kMarker, false) == plain && cfg.Glow(GlowText::kComment, true).color == 0x00FF00FF);
  EXPECT(!cfg.Glow(GlowText::kPager, false).on && !cfg.Glow(GlowText::kPager, true).on);
  EXPECT(cfg.has_disabled_pager_color && cfg.disabled_pager_color == 0x445566FF);
  // 描边和几种效果整组跟随，写了颜色就整组用自己的；填充和模糊不跟随
  {
    using namespace suzu::render;
    const AppearanceConfig t = Parse(
        "{\"text_outline_color\":\"#FF000080\",\"text_outline_width\":2,\"text_outline_position\":\"inside\",\"text_outline_ramp\":\"#FF0000@0,#0000FF@1\","
        "\"highlight_text_outline_color\":\"#00FF00\",\"label_outline_color\":\"none\",\"text_shadow_color\":\"#000000\",\"text_shadow_x\":3,\"text_fill\":\"radial\","
        "\"text_fill_ramp\":\"#FF0000@0,#0000FF@1\",\"text_blur\":2,\"comment_fill\":\"image\",\"comment_fill_image\":\"a.png\",\"marker_fill\":\"image\"}");
    const TextStyle &a = t.Style(GlowText::kText, false), &b = t.Style(GlowText::kText, true);
    EXPECT(a.edge.width == 2 && a.edge.color == 0xFF000080 && a.edge.side == EdgeSide::kInside && a.edge.ramp.count == 2);
    EXPECT(b.edge.width == 1 && b.edge.color == 0x00FF00FF && b.edge.side == EdgeSide::kOutside && b.edge.ramp.count == 0);
    EXPECT(!t.Style(GlowText::kLabel, false).edge.on && t.Style(GlowText::kLabel, true).edge.color == 0x00FF00FF && t.Style(GlowText::kComment, false).edge.width == 2);
    EXPECT(a.shadow.on && a.shadow.x == 3 && a.shadow.y == 1 && b.shadow.x == 3 && !t.Style(GlowText::kPager, false).shadow.on);
    EXPECT(a.fill.kind == TextPaint::kRadial && a.blur == 2 && b.fill.kind == TextPaint::kSolid && b.blur == 0);
    EXPECT(t.Style(GlowText::kComment, false).fill.kind == TextPaint::kImage && t.fill_images[2][0] == "a.png" && t.Style(GlowText::kMarker, false).fill.kind == TextPaint::kSolid);
  }
  EXPECT(cfg.label == 0x010203FF && cfg.comment == 0x6B7280FF);
}

void TestKeyIsolation() {
  const AppearanceConfig cfg = Parse(
      "{\"other_style_saved\":true,\"other_font_size\":22,\"other_shadow_mode\":\"none\","
      "\"font_size_source\":20,\"theme\":\"\\\"font_size\\\": 13\","
      "\"other_border_width\":4,\"background_source\":\"src.png\"}");
  EXPECT(Near(cfg.font_size, 16));
  EXPECT(cfg.shadow_mode == ShadowMode::kSystem);
  EXPECT(Near(cfg.border_width, 0));
  EXPECT(cfg.background_image.empty());
  EXPECT(!cfg.decorations_enabled);

  // 后出现的同名键在前面的 other_ 键之后也能读到
  const AppearanceConfig b = Parse("{\"other_badge_scale\":2,\"badge_scale\":1.5}");
  EXPECT(Near(b.badge_scale, 1.5f));

  // 嵌套的值整体跳过，后面的键照常读
  const AppearanceConfig n =
      Parse("{\"framePieces\":{\"top\":\"a.png\",\"x\":[1,2,{\"y\":3}]},\"font_size\":20}");
  EXPECT(Near(n.font_size, 20));

  AppearanceConfig broken;
  EXPECT(!ParseAppearanceJson("{\"font_size\":20,\"theme\":\"da", broken));
  EXPECT(!ParseAppearanceJson("", broken));
}

void TestColors() {
  uint32_t c = 0;
  EXPECT(ParseHexColor("#11223344", c) && c == 0x11223344u);
  EXPECT(ParseHexColor("#a0b0c0", c) && c == 0xA0B0C0FFu);
  EXPECT(!ParseHexColor("#abc", c));
  EXPECT(!ParseHexColor("#GG0000", c));
  EXPECT(!ParseHexColor("112233", c));
  const AppearanceConfig cfg =
      Parse("{\"color_panel_bg\":\"#FFFFFF80\",\"shadow_color\":\"#FF000033\","
            "\"border_color\":\"bad\"}");
  EXPECT(cfg.panel_bg == 0xFFFFFF80u);
  EXPECT(cfg.shadow.color == 0xFF000033u);
  EXPECT(cfg.border_color == 0xC8C8CCFFu);
}

void TestRanges() {
  const AppearanceConfig cfg = Parse(
      "{\"panel_padding_x\":22,\"panel_padding_y\":30,\"font_size\":40,\"badge_scale\":3,"
      "\"badge_offset_x\":-20,\"badge_offset_y\":9,\"shadow_radius\":50,\"shadow_spread\":-1,"
      "\"shadow_offset_y\":25,\"background_mask_opacity\":1,\"background_scroll_speed\":0,"
      "\"background_align\":0.6,\"widget_anchor\":0.9,\"widget_x\":900,\"widget_y\":-200,"
      "\"widget_size\":4,\"frame_slice_top\":20000,\"frame_slice_left\":3.6,\"frame_scale\":10,"
      "\"border_width\":9,\"highlight_shadow_spread\":25}");
  EXPECT(Near(cfg.panel_padding_x, 22));
  EXPECT(Near(cfg.panel_padding_y, 20));
  EXPECT(Near(cfg.font_size, 24));
  EXPECT(Near(cfg.badge_scale, 2));
  EXPECT(Near(cfg.badge_offset_x, -8));
  EXPECT(Near(cfg.badge_offset_y, 8));
  EXPECT(Near(cfg.shadow.radius, 30));
  EXPECT(Near(cfg.shadow.spread, 0));
  EXPECT(Near(cfg.shadow.offset_y, 20));
  EXPECT(Near(cfg.background_mask_opacity, 0.95f));
  EXPECT(Near(cfg.background_scroll_speed, 2));
  EXPECT(Near(cfg.background_align, 0.5f));
  EXPECT(Near(cfg.widget_anchor, 1));
  EXPECT(Near(cfg.widget_x, 600));
  EXPECT(Near(cfg.widget_y, -160));
  EXPECT(Near(cfg.widget_size, 16));
  EXPECT(cfg.frame_slice_top == 16384);
  EXPECT(cfg.frame_slice_left == 4);
  EXPECT(Near(cfg.frame_parts[0].scale, 8));
  EXPECT(Near(cfg.border_width, 8));
  EXPECT(Near(cfg.hl_shadow.spread, 20));
  const AppearanceConfig low = Parse("{\"badge_scale\":0.1,\"background_align\":0.2}");
  EXPECT(Near(low.badge_scale, 0.5f));
  EXPECT(Near(low.background_align, 0));
}

void TestBorderAndShadowMode() {
  const AppearanceConfig a = Parse("{\"border_width\":2,\"shadow_mode\":\"custom\"}");
  float t = 0, r = 0, b = 0, l = 0;
  a.BorderInsets(t, r, b, l);
  EXPECT(Near(t, 2) && Near(r, 2) && Near(b, 2) && Near(l, 2));
  EXPECT(a.HasBorder());
  EXPECT(a.shadow_mode == ShadowMode::kCustom);
  const AppearanceConfig p = Parse(
      "{\"border_width\":2,\"border_per_side\":true,\"border_top\":0,\"border_right\":0,"
      "\"border_bottom\":3,\"border_left\":0,\"shadow_mode\":\"none\"}");
  p.BorderInsets(t, r, b, l);
  EXPECT(Near(t, 0) && Near(b, 3) && Near(l, 0));
  EXPECT(p.shadow_mode == ShadowMode::kNone);
  const AppearanceConfig z = Parse("{\"border_per_side\":true,\"border_width\":4}");
  EXPECT(!z.HasBorder());
}

// 缺开关的旧配置按有没有装饰推断；明确写了开关就照开关
void TestDecorationsSwitch() {
  EXPECT(Parse("{\"background_image\":\"bg.png\"}").decorations_enabled);
  EXPECT(Parse("{\"widget_image\":\"w.png\"}").decorations_enabled);
  EXPECT(Parse("{\"frame_image\":\"f.png\"}").decorations_enabled);
  EXPECT(Parse("{\"frame_mode\":\"pieces\",\"frame_piece_top\":\"t.png\"}").decorations_enabled);
  // 分块模式下整图不算
  EXPECT(!Parse("{\"frame_mode\":\"pieces\",\"frame_image\":\"f.png\"}").decorations_enabled);
  EXPECT(!Parse("{\"decorations_enabled\":false,\"background_image\":\"bg.png\"}")
              .decorations_enabled);
  EXPECT(Parse("{\"decorations_enabled\":true}").decorations_enabled);
}

void TestFrameParts() {
  // 整图：八块都用整体设置
  const AppearanceConfig whole = Parse(
      "{\"frame_image\":\"f.png\",\"frame_scale\":3,\"frame_edge\":\"stretch\","
      "\"frame_pixelated\":true,\"frame_part_top_scale\":1}");
  for (const FramePart& p : whole.frame_parts) {
    EXPECT(Near(p.scale, 3) && p.edge == FrameEdge::kStretch && p.pixelated);
  }
  const AppearanceConfig pieces = Parse(
      "{\"frame_mode\":\"pieces\",\"frame_scale\":3,\"frame_piece_top\":\"t.png\","
      "\"frame_part_top_scale\":4.6,\"frame_part_top_pixelated\":true,\"frame_part_top_x\":70,"
      "\"frame_part_top_y\":-3,\"frame_piece_left\":\"l.png\",\"frame_part_left_scale\":3,"
      "\"frame_piece_right\":\"r.png\",\"frame_part_bottom_scale\":1.5}");
  const FramePart& top = pieces.frame_parts[static_cast<int>(FramePiece::kTop)];
  EXPECT(Near(top.scale, 5) && top.pixelated && Near(top.x, 64) && Near(top.y, -3));
  EXPECT(top.edge == FrameEdge::kStretch);
  const FramePart& left = pieces.frame_parts[static_cast<int>(FramePiece::kLeft)];
  EXPECT(Near(left.scale, 2) && !left.pixelated);
  // 有图没写分块参数：沿用整体设置（缩放收进 0.25–2，铺设方式 tile）
  const FramePart& right = pieces.frame_parts[static_cast<int>(FramePiece::kRight)];
  EXPECT(Near(right.scale, 2) && right.edge == FrameEdge::kTile);
  // 没有图的位置不认分块参数
  const FramePart& bottom = pieces.frame_parts[static_cast<int>(FramePiece::kBottom)];
  EXPECT(Near(bottom.scale, 0.5f));
  EXPECT(pieces.HasFrame());
  EXPECT(pieces.frame_pieces[static_cast<int>(FramePiece::kTop)] == "t.png");
  EXPECT(!pieces.widget_flipped);
  AppearanceConfig flipped;
  EXPECT(ParseAppearanceJson(R"({"widget_flipped":true})", flipped));
  EXPECT(flipped.widget_flipped);
}

void TestBackgroundGeometry() {
  using namespace suzu::win::tip::skin;
  Strip st;
  EXPECT(BackgroundStrip(100, 30, 20, 10, false, 0, false, false, st));
  EXPECT(Near(st.tile_h, 30) && Near(st.tile_w, 60) && Near(st.first_x, 0) && st.count == 1);
  EXPECT(BackgroundStrip(100, 30, 20, 10, false, 1, false, false, st));
  EXPECT(Near(st.first_x, 40) && st.count == 1);
  EXPECT(BackgroundStrip(100, 30, 20, 10, false, 1, true, false, st));
  EXPECT(Near(st.first_x, -20) && st.count == 2);
  EXPECT(BackgroundStrip(100, 30, 20, 10, false, 0.5f, true, true, st));
  EXPECT(Near(st.first_x, 0) && st.count == 3);
  // 像素画按整数倍放大到不低于候选框高度，上下均分裁掉
  EXPECT(BackgroundStrip(100, 30, 16, 8, true, 0, false, false, st));
  EXPECT(Near(st.tile_h, 32) && Near(st.tile_w, 64) && Near(st.y, -1));
  EXPECT(BackgroundStrip(100, 32, 16, 8, true, 0, false, false, st));
  EXPECT(Near(st.tile_h, 32));
  EXPECT(!BackgroundStrip(100, 30, 0, 8, true, 0, false, false, st));
  // W9：极窄长图（1×16384）段宽下限 1 像素，段数受上限约束，不失控
  EXPECT(BackgroundStrip(600, 40, 1, 16384, false, 0, true, false, st));
  EXPECT(st.tile_w >= 1.0f && st.count <= 512);
  EXPECT(BackgroundStrip(600, 40, 1, 16384, false, 0, false, true, st));
  EXPECT(st.tile_w >= 1.0f && st.count <= 512);

  const RectF fill = AspectRect(100, 50, 10, 10, true);
  EXPECT(Near(fill.left, 0) && Near(fill.top, -25) && Near(fill.right, 100) && Near(fill.bottom, 75));
  const RectF fit = AspectRect(100, 50, 10, 10, false);
  EXPECT(Near(fit.left, 25) && Near(fit.top, 0) && Near(fit.right, 75));

  EXPECT(Near(ScrollOffset(2.5, 10, 20), 5));
  EXPECT(Near(ScrollOffset(0, 10, 20), 0));
  EXPECT(Near(ScrollOffset(3, 10, 0), 0));
}

void TestFrameGeometry() {
  using namespace suzu::win::tip::skin;
  auto runs = FrameRuns(100, 30, FrameEdge::kStretch, false);
  EXPECT(runs.size() == 1 && Near(runs[0].length, 100));
  runs = FrameRuns(100, 30, FrameEdge::kTile, false);
  EXPECT(runs.size() == 3 && Near(runs[2].start, 200.0f / 3) && Near(runs[0].length, 100.0f / 3));
  runs = FrameRuns(100, 30, FrameEdge::kTile, true);
  EXPECT(runs.size() == 4 && Near(runs[1].start, 30) && Near(runs[2].start, 70) &&
         Near(runs[3].start, 40));
  EXPECT(FrameRuns(0, 30, FrameEdge::kTile, true).empty());

  FramePart part;
  part.scale = 2;
  part.x = 2;
  part.y = 4;
  const RectF tl = FramePieceRect(FramePiece::kTopLeft, 10, 6, part, 100, 40, 1.5f);
  EXPECT(Near(tl.left, -27) && Near(tl.top, -24) && Near(tl.right, 3) && Near(tl.bottom, -6));
  part.x = 0;
  part.y = 0;
  const RectF bottom = FramePieceRect(FramePiece::kBottom, 10, 6, part, 100, 40, 1);
  EXPECT(Near(bottom.left, 0) && Near(bottom.top, 40) && Near(bottom.right, 100) &&
         Near(bottom.bottom, 52));
  const RectF right = FramePieceRect(FramePiece::kRight, 10, 6, part, 100, 40, 1);
  EXPECT(Near(right.left, 100) && Near(right.right, 120) && Near(right.bottom, 40));

  const auto s = SliceRects(10, 10, 2, 3, 4, 1);
  const auto at = [&](FramePiece p) { return s[static_cast<int>(p)]; };
  EXPECT(at(FramePiece::kTopLeft).w == 1 && at(FramePiece::kTopLeft).h == 2);
  EXPECT(at(FramePiece::kTop).x == 1 && at(FramePiece::kTop).w == 6);
  EXPECT(at(FramePiece::kTopRight).x == 7 && at(FramePiece::kTopRight).w == 3);
  EXPECT(at(FramePiece::kLeft).y == 2 && at(FramePiece::kLeft).h == 4);
  EXPECT(at(FramePiece::kBottomRight).x == 7 && at(FramePiece::kBottomRight).y == 6 &&
         at(FramePiece::kBottomRight).h == 4);
  // 切线超出图片时收紧，空块宽高为 0：左切线收到 10 后中间和右侧都没有宽度
  const auto big = SliceRects(10, 10, 0, 5, 0, 20);
  EXPECT(big[static_cast<int>(FramePiece::kLeft)].w == 10 && big[static_cast<int>(FramePiece::kLeft)].h == 10);
  EXPECT(big[static_cast<int>(FramePiece::kTop)].w == 0);
  EXPECT(big[static_cast<int>(FramePiece::kTopRight)].w == 0);
}

void TestWidgetAndShadowGeometry() {
  using namespace suzu::win::tip::skin;
  EXPECT(Near(WidgetWidth(30, 20, 40), 60));
  EXPECT(Near(WidgetWidth(0, 20, 40), 0));
  RectF w = WidgetRect(200, 40, 40, 1, -8, 5);
  EXPECT(Near(w.left, 152) && Near(w.top, -45) && Near(w.bottom, -5));
  w = WidgetRect(200, 40, 40, 0.5f, 0, 0);
  EXPECT(Near(w.left, 80) && Near(w.bottom, 0));
  w = WidgetRect(200, 40, 40, 0, 8, -10);
  EXPECT(Near(w.left, 8) && Near(w.top, -30));

  const RectF e = ShadowExtent(RectF{0, 0, 100, 40}, 8, 2, 0, 3);
  EXPECT(Near(e.left, -19) && Near(e.top, -16) && Near(e.right, 119) && Near(e.bottom, 62));
  const RectF u = Union(RectF{0, 0, 10, 10}, RectF{-5, 2, 3, 20});
  EXPECT(Near(u.left, -5) && Near(u.top, 0) && Near(u.right, 10) && Near(u.bottom, 20));
  EXPECT(Near(Union(RectF{}, RectF{1, 1, 2, 2}).left, 1));
}

void TestShadowMask() {
  using namespace suzu::win::tip::skin;
  const auto none = BoxBlurRadii(0);
  EXPECT(none[0] == 0 && none[1] == 0 && none[2] == 0);
  const auto r4 = BoxBlurRadii(4);
  EXPECT(r4[0] > 0 && r4[0] <= r4[2]);

  int pad = 0;
  const std::vector<uint8_t> sharp = BlurredRoundedRectMask(20, 10, 0, 0, pad);
  EXPECT(pad == 1);
  const int sw = 20 + 2 * pad;
  EXPECT(sharp.size() == static_cast<size_t>(sw * (10 + 2 * pad)));
  EXPECT(sharp[static_cast<size_t>(5 * sw + 10)] == 255);
  EXPECT(sharp[0] == 0);

  int bpad = 0;
  const std::vector<uint8_t> blur = BlurredRoundedRectMask(20, 10, 4, 4, bpad);
  const int bw = 20 + 2 * bpad;
  const int bh = 10 + 2 * bpad;
  EXPECT(blur.size() == static_cast<size_t>(bw * bh));
  long sum_sharp = 0, sum_blur = 0;
  const std::vector<uint8_t> rounded = BlurredRoundedRectMask(20, 10, 4, 0, pad);
  for (uint8_t v : rounded) sum_sharp += v;
  for (uint8_t v : blur) sum_blur += v;
  // 模糊不改变总量，只把边缘摊开
  EXPECT(std::labs(sum_blur - sum_sharp) < sum_sharp / 50);
  // 左右、上下对称；边上的值小于中心
  bool symmetric = true;
  for (int y = 0; y < bh; ++y) {
    for (int x = 0; x < bw; ++x) {
      if (std::abs(blur[static_cast<size_t>(y * bw + x)] -
                   blur[static_cast<size_t>(y * bw + (bw - 1 - x))]) > 1 ||
          std::abs(blur[static_cast<size_t>(y * bw + x)] -
                   blur[static_cast<size_t>((bh - 1 - y) * bw + x)]) > 1) {
        symmetric = false;
      }
    }
  }
  EXPECT(symmetric);
  EXPECT(blur[0] < blur[static_cast<size_t>(bh / 2 * bw + bw / 2)]);

  EXPECT(ShadowMaskSpan(1000, 6, 10) == 35);
  EXPECT(ShadowMaskSpan(20, 6, 10) == 20);
}

// AI 标志缩放时中心高度不变；x 正值离候选词更远，y 正值向上
void TestBadgeLayout() {
  using namespace suzu::win::tip::skin;
  const float em = 16, ratio = 0.74f, row_top = 10, line_h = 24;
  for (float scale : {0.5f, 1.0f, 2.0f}) {
    const BadgeMetrics m = BadgeLayout(em, ratio, row_top, line_h, 1, scale, 0, 0, 4);
    EXPECT(Near(m.top + m.side / 2, row_top + line_h / 2));
    EXPECT(Near(m.side, em * ratio * scale));
  }
  const BadgeMetrics base = BadgeLayout(em, ratio, row_top, line_h, 1.5f, 1, 0, 0, 4);
  EXPECT(Near(base.lead, em * 0.1f));
  const BadgeMetrics up = BadgeLayout(em, ratio, row_top, line_h, 1.5f, 1, 8, 4, 4);
  EXPECT(Near(up.top, base.top - 6));
  EXPECT(Near(up.lead, em * 0.1f + 12));
  const BadgeMetrics left = BadgeLayout(em, ratio, row_top, line_h, 1.5f, 1, -8, -4, 4);
  EXPECT(Near(left.lead, -6));
  EXPECT(Near(left.top, base.top + 6));
  // 缩小候选窗时，标记在屏幕上不小于 10；本来就更小的、放大的都不动
  const auto shown = [&](float zoom, float scale) { return BadgeScaleAt(zoom, em, ratio, scale) * em * ratio * zoom; };
  EXPECT(BadgeScaleAt(1, em, ratio, 1) == 1 && BadgeScaleAt(1.5f, em, ratio, 0.5f) == 0.5f);
  EXPECT(Near(shown(0.7f, 1), 10) && Near(shown(0.7f, 0.5f), em * ratio * 0.5f));
  EXPECT(Near(shown(0.9f, 1), em * ratio * 0.9f));
}

void TestAnimationFrames() {
  using namespace suzu::win::tip::skin;
  const std::vector<double> delays{0.1, 0.2, 0.3};
  double next = 0;
  EXPECT(AnimationFrameAt(delays, 0.05, next) == 0 && std::fabs(next - 0.05) < 1e-9);
  EXPECT(AnimationFrameAt(delays, 0.25, next) == 1);
  EXPECT(AnimationFrameAt(delays, 0.45, next) == 2);
  EXPECT(AnimationFrameAt(delays, 0.65, next) == 0);
  EXPECT(AnimationFrameAt(std::vector<double>{0.1}, 5, next) == 0 && next == 0);
  EXPECT(AnimationFrameAt(std::vector<double>{}, 5, next) == 0);
}

// —— 图片异步解码：CandidateSkin 随输入法实例复用，Deactivate（CancelAsync）后再激活仍要能解码 ——

constexpr UINT kTestSkinMsg = WM_APP + 1;

// 等待后台解码投递结果并换入，超时返回 false
bool PumpSkin(CandidateSkin& skin, const AppearanceConfig& cfg, HWND hwnd) {
  const ULONGLONG deadline = GetTickCount64() + 5000;
  while (GetTickCount64() < deadline) {
    MSG msg{};
    while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
      if (msg.message == kTestSkinMsg) {
        skin.ApplyAsyncResults(cfg);
        return true;
      }
    }
    Sleep(5);
  }
  return false;
}

bool WriteTestPng(const std::wstring& path, uint8_t shade) {
  suzu::win::skin::Animation anim;
  anim.width = 8;
  anim.height = 6;
  anim.frames.emplace_back(static_cast<size_t>(8 * 6 * 4), shade);
  anim.delays.push_back(0.1);
  return suzu::win::skin::EncodePngFile(path, anim);
}

void CheckDecodeCycle(const AppearanceConfig& cfg, const std::wstring& user_dir, HWND hwnd,
                      bool expect_bg) {
  // 1）新实例首次解码
  {
    CandidateSkin skin;
    skin.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    EXPECT(PumpSkin(skin, cfg, hwnd));
    EXPECT(skin.HasWidget());
    if (expect_bg) EXPECT(skin.HasBackground());
  }
  // 2）解码途中被 Deactivate，再次激活后重新解码
  {
    CandidateSkin skin;
    skin.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    skin.CancelAsync();
    skin.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    EXPECT(PumpSkin(skin, cfg, hwnd));
    EXPECT(skin.HasWidget());
    if (expect_bg) EXPECT(skin.HasBackground());
  }
}

void TestAsyncDecodeAcrossDeactivate() {
  HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr,
                              nullptr);
  EXPECT(hwnd != nullptr);
  if (hwnd == nullptr) return;

  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring user_dir =
      std::wstring(tmp) + L"suzu_tip_skin_test_" + std::to_wstring(GetCurrentProcessId());
  const std::wstring skins = suzu::win::skin::SkinsDir(user_dir);
  CreateDirectoryW(user_dir.c_str(), nullptr);
  CreateDirectoryW(skins.c_str(), nullptr);
  const std::wstring widget = skins + L"\\widget-test.png";
  EXPECT(WriteTestPng(widget, 0x80));

  AppearanceConfig cfg = Parse(R"({"decorations_enabled":true,"widget_image":"widget-test.png"})");
  CheckDecodeCycle(cfg, user_dir, hwnd, false);

  // 3）已画出挂件后 Deactivate，再激活时图片被换掉，也要解码出新图
  {
    CandidateSkin skin;
    skin.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    EXPECT(PumpSkin(skin, cfg, hwnd));
    skin.CancelAsync();
    Sleep(20);
    EXPECT(WriteTestPng(widget, 0x40));
    skin.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    EXPECT(PumpSkin(skin, cfg, hwnd));
    EXPECT(skin.HasWidget());
  }

  // 连接销毁后立即复用已解码帧。同名文件被替换后不能沿用旧图。
  {
    auto cache = std::make_shared<CandidateSkin::Cache>();
    {
      CandidateSkin first(cache);
      first.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
      EXPECT(PumpSkin(first, cfg, hwnd));
      EXPECT(first.HasWidget());
    }
    CandidateSkin next(cache);
    EXPECT(next.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg));
    EXPECT(next.HasWidget());
    Sleep(20);
    EXPECT(WriteTestPng(widget, 0x70));
    CandidateSkin changed(cache);
    changed.BeginSync(cfg, user_dir, hwnd, kTestSkinMsg);
    EXPECT(!changed.HasWidget());
    EXPECT(PumpSkin(changed, cfg, hwnd));
    EXPECT(changed.HasWidget());
  }

  // 可选：SUZU_TEST_USER_DIR 指向真实用户目录时，用其中的外观与图片再走一遍
  wchar_t real[MAX_PATH]{};
  if (GetEnvironmentVariableW(L"SUZU_TEST_USER_DIR", real, MAX_PATH) > 0) {
    std::ifstream in(std::wstring(real) + L"\\suzu_appearance.json", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    AppearanceConfig real_cfg = Parse(ss.str());
    EXPECT(real_cfg.decorations_enabled && !real_cfg.widget_image.empty());
    CheckDecodeCycle(real_cfg, real, hwnd, !real_cfg.background_image.empty());
    std::cout << "real user dir checked\n";
  }

  DeleteFileW(widget.c_str());
  RemoveDirectoryW(skins.c_str());
  RemoveDirectoryW(user_dir.c_str());
  DestroyWindow(hwnd);
}

}  // namespace

void TestCommentSplit() {
  AppearanceConfig cfg;
  EXPECT(cfg.show_comment && cfg.show_comment_text && cfg.show_model_badge);
  EXPECT(!cfg.show_preedit);
  EXPECT(Parse(R"({"show_preedit":true})").show_preedit);
  CommentParts p = SplitComment(L"shang \u25C7", cfg);
  EXPECT(p.text == L"shang");
  EXPECT(p.marks == L"\u25C7");
  p = SplitComment(L"\u2756 \u25C7\uFE0E", cfg);
  EXPECT(p.text.empty());
  EXPECT(p.marks == L"\u2756\u25C7\uFE0E");

  cfg = Parse(R"({"show_comment":false})");
  p = SplitComment(L"shang \u25C7", cfg);
  EXPECT(p.text.empty() && p.marks.empty());

  cfg = Parse(R"({"show_comment_text":false})");
  EXPECT(cfg.show_comment && !cfg.show_comment_text);
  p = SplitComment(L"shang \u25C7", cfg);
  EXPECT(p.text.empty());
  EXPECT(p.marks == L"\u25C7");

  cfg = Parse(R"({"show_model_badge":false})");
  EXPECT(cfg.show_comment && !cfg.show_model_badge);
  p = SplitComment(L"shang \u25C7", cfg);
  EXPECT(p.text == L"shang");
  EXPECT(p.marks.empty());
}

// 把描边画到 200×60 的位图上，返回每个像素的不透明度
std::vector<uint8_t> DrawBorder(const std::string& json, float radius, float scale = 1.0f) {
  using Microsoft::WRL::ComPtr;
  constexpr UINT kW = 200, kH = 60;
  std::vector<uint8_t> alpha(kW * kH);
  ComPtr<IWICImagingFactory> wic;
  ComPtr<ID2D1Factory> d2d;
  ComPtr<IWICBitmap> bitmap;
  ComPtr<ID2D1RenderTarget> rt;
  ComPtr<ID2D1SolidColorBrush> brush;
  EXPECT(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))));
  EXPECT(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())));
  if (!wic || !d2d) return alpha;
  EXPECT(SUCCEEDED(wic->CreateBitmap(kW, kH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)));
  const auto props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
  EXPECT(SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), props, &rt)));
  if (!rt) return alpha;
  EXPECT(SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brush)));
  rt->BeginDraw();
  rt->Clear(D2D1::ColorF(0, 0, 0, 0));
  DrawPanelBorder(d2d.Get(), rt.Get(), brush.Get(), Parse(json), kW, kH, suzu::render::EvenCorners(radius), scale);
  EXPECT(SUCCEEDED(rt->EndDraw()));
  std::vector<uint8_t> px(kW * kH * 4);
  EXPECT(SUCCEEDED(bitmap->CopyPixels(nullptr, kW * 4, static_cast<UINT>(px.size()), px.data())));
  for (size_t i = 0; i < alpha.size(); ++i) alpha[i] = px[i * 4 + 3];
  return alpha;
}

// GitHub #12：只设一条边时，另一头的圆角不应露出描边
void TestPanelBorderPerSide() {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const auto max_in = [](const std::vector<uint8_t>& a, int x0, int y0, int x1, int y1) {
    int m = 0;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) m = std::max<int>(m, a[y * 200 + x]);
    }
    return m;
  };
  const auto side = [](int t, int r, int b, int l) {
    return "{\"border_per_side\":true,\"border_top\":" + std::to_string(t) + ",\"border_right\":" + std::to_string(r) +
           ",\"border_bottom\":" + std::to_string(b) + ",\"border_left\":" + std::to_string(l) + "}";
  };
  for (const float radius : {0.0f, 6.0f, 16.0f}) {
    for (const float scale : {1.0f, 1.25f, 2.0f}) {
      const float r = radius * scale;
      const int reach = static_cast<int>(std::ceil((std::max)(r, 4 * scale)));  // 描边最多延伸到这么远
      auto a = DrawBorder(side(0, 0, 0, 4), r, scale);
      EXPECT(a[30 * 200 + 1] == 255);
      EXPECT(max_in(a, reach + 1, 0, 200, 60) <= 2);
      a = DrawBorder(side(0, 4, 0, 0), r, scale);
      EXPECT(a[30 * 200 + 198] == 255);
      EXPECT(max_in(a, 0, 0, 199 - reach, 60) <= 2);
      a = DrawBorder(side(4, 0, 0, 0), r, scale);
      EXPECT(a[1 * 200 + 100] == 255);
      EXPECT(max_in(a, 0, reach + 1, 200, 60) <= 2);
      a = DrawBorder(side(0, 0, 4, 0), r, scale);
      EXPECT(a[58 * 200 + 100] == 255);
      EXPECT(max_in(a, 0, 0, 200, 59 - reach) <= 2);
    }
  }
  // 相邻两条边在拐角处相连，对角不受影响
  auto a = DrawBorder(side(3, 0, 0, 3), 10);
  EXPECT(a[4 * 200 + 4] > 200);
  EXPECT(max_in(a, 180, 40, 200, 60) <= 2);
  // 四边一样粗：分开设置与统一设置相同，中间是空的
  a = DrawBorder(side(2, 2, 2, 2), 8);
  EXPECT(a == DrawBorder("{\"border_width\":2}", 8));
  EXPECT(a[1 * 200 + 100] == 255 && a[30 * 200 + 198] == 255);
  EXPECT(max_in(a, 9, 9, 191, 51) == 0);
  if (SUCCEEDED(com)) CoUninitialize();
}

// 像素字：格数、每格多大、定成有或没有、放大
void TestPixelText() {
  EXPECT(pixel::OwnGrid(L"Fusion Pixel 12px Prop zh-Hans") == 12 && pixel::OwnGrid(L"Fusion Pixel 10px Prop zh-Hans") == 10);
  EXPECT(pixel::OwnGrid(L"Segoe UI") == 0 && pixel::OwnGrid(L"") == 0 && pixel::OwnGrid(L"A 3px B") == 0 && pixel::OwnGrid(L"Axpx") == 0);
  EXPECT(pixel::CellSize(2.05f) == 2 && pixel::CellSize(1.5f) == 1.5f && pixel::CellSize(0.97f) == 1 && pixel::CellSize(0.6f) == 0);

  pixel::Block b{2, 1, {50, 0, 0, 100, 0, 60, 0, 120}};
  pixel::Harden(b, false);   // 100 不到四成半，120 够了，颜色还原成不透明的
  EXPECT(b.pixels == (std::vector<uint8_t>{0, 0, 0, 0, 0, 127, 0, 255}));

  const pixel::Block two = pixel::Enlarge(b, 2);
  EXPECT(two.width == 4 && two.height == 2 && two.pixels[4 + 3] == 0 && two.pixels[2 * 4 + 3] == 255);
  const pixel::Block half = pixel::Enlarge(b, 1.5f);   // 中间那个像素两格各占一半
  EXPECT(half.width == 3 && half.height == 2 && half.pixels[3] == 0 && std::abs(half.pixels[4 + 3] - 128) <= 1 && half.pixels[8 + 3] == 255);
  EXPECT(pixel::Enlarge({}, 2).pixels.empty() && pixel::Enlarge(b, 0).pixels.empty());
}

int main() {
  TestPixelText();
  TestOldFileCompat();
  TestKeyIsolation();
  TestFontWeights();
  TestColors();
  TestRanges();
  TestBorderAndShadowMode();
  TestPanelBorderPerSide();
  TestDecorationsSwitch();
  TestFrameParts();
  TestBackgroundGeometry();
  TestFrameGeometry();
  TestWidgetAndShadowGeometry();
  TestShadowMask();
  TestCommentSplit();
  TestBadgeLayout();
  TestAnimationFrames();
  TestAsyncDecodeAcrossDeactivate();

  if (g_failures > 0) {
    std::cerr << g_failures << " TIP skin test(s) failed.\n";
    return 1;
  }
  std::cout << "All suzu_win_tip_skin_tests passed.\n";
  return 0;
}
