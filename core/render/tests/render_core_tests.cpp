#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "suzu/render/c_api.h"
#include "suzu/render/comment.h"
#include "suzu/render/display_list.h"
#include "suzu/render/image_ops.h"
#include "suzu/render/scene_theme.h"
#include "suzu/render/skin_geom.h"
#include "test_util.h"

int g_failed = 0;

namespace {

void TestCommentSplitAndInvalidUtf8() {
  using namespace suzu::render;
  {
    auto p = SplitCommentUtf8("ni hao \xE2\x97\x87\xEF\xB8\x8E \xE2\x9D\x96", true, false);
    CHECK(p.text == "ni hao");
    CHECK(p.marks.empty());
  }
  {
    auto p = SplitCommentUtf8("ni hao \xE2\x97\x87\xEF\xB8\x8E \xE2\x9D\x96", false, true);
    CHECK(p.text.empty());
    CHECK(p.marks == "\xE2\x97\x87\xEF\xB8\x8E\xE2\x9D\x96");
  }
  {
    // 自定义 AI 标志带 U+FE0E：一并分走，文字末尾不留不可见字符
    auto p = SplitCommentUtf8("shuru \xE2\x98\x85\xEF\xB8\x8E", true, true, {"\xE2\x98\x85"});
    CHECK(p.text == "shuru");
    CHECK(p.marks == "\xE2\x98\x85\xEF\xB8\x8E");
  }
  {
    // 非法 UTF-8 字节必须原样保留，不能转码成其他字符
    std::string raw = "ab\xFF\xFE" "cd \xE2\x97\x87";
    auto p = SplitCommentUtf8(raw, true, true);
    CHECK(p.text == std::string("ab\xFF\xFE" "cd"));
    CHECK(p.marks == "\xE2\x97\x87");
  }
}

void TestSkinGeom() {
  using namespace suzu::render;
  BackgroundStripLayout st{};
  CHECK(ComputeBackgroundStrip(300, 48, 100, 50, false, 0.5f, true, false, st));
  CHECK(st.count >= 4);
  CHECK(std::fabs(st.tile_h - 48.0f) < 0.01f);

  const float ww = ComputeWidgetWidth(200, 100, 48.0f);
  CHECK(std::fabs(ww - 96.0f) < 0.01f);
  const RectF wr = ComputeWidgetRect(300.0f, ww, 48.0f, 1.0f, 0.0f, -6.0f);
  CHECK(std::fabs(wr.right - 300.0f) < 0.01f);
  CHECK(std::fabs(wr.top - (-42.0f)) < 0.01f);

  double next = 0;
  CHECK(ComputeAnimationFrameAt({0.1, 0.2, 0.3}, 0.15, next) == 1);
  CHECK(std::fabs(next - 0.15) < 1e-6);
}

void TestImageOpsLinearPremul() {
  using namespace suzu::render;
  const int sw = 32, sh = 32;
  std::vector<uint8_t> src(sw * sh * 4, 0);
  for (int y = 8; y < 24; ++y) {
    for (int x = 8; x < 24; ++x) {
      const size_t p = (static_cast<size_t>(y) * sw + x) * 4;
      src[p + 0] = 255;
      src[p + 1] = 255;
      src[p + 2] = 255;
      src[p + 3] = 255;
    }
  }
  std::vector<uint8_t> dst;
  CHECK(ResizePbgraLinearLanczos3(src.data(), sw, sh, 16, 16, dst));
  CHECK(dst.size() == 16 * 16 * 4);
  CHECK(dst[3] == 0);
  const size_t mid = (8 * 16 + 8) * 4;
  CHECK(dst[mid + 3] == 255);
  CHECK(dst[mid + 0] >= 250 && dst[mid + 1] >= 250 && dst[mid + 2] >= 250);
  for (size_t i = 0; i < dst.size(); i += 4) {
    CHECK(dst[i + 0] <= dst[i + 3]);
    CHECK(dst[i + 1] <= dst[i + 3]);
    CHECK(dst[i + 2] <= dst[i + 3]);
  }
}

void TestVerticalPillNoOverflowAndStrokeInset() {
  using namespace suzu::render;
  RenderSession session;
  CandidateSnapshot snap;
  snap.preedit = "shu ru fa";
  snap.highlighted = 0;
  snap.page_no = 1;
  snap.is_last_page = false;
  snap.candidates = {
      {"1", "shurufa", "py \xE2\x97\x87"},
      {"2", "shuru", ""},
      {"3", "sulu", ""},
  };

  Appearance ap;
  ap.orientation = LayoutOrientation::kVertical;
  ap.show_preedit = true;
  ap.border_width = 1.0f;

  RenderPipelineConfig pipe;
  pipe.render_template.kind = RenderTemplateKind::kFloatingPill;

  TextMeasurer measurer = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px * 0.9f};
  };

  // 2x DPI 下检验：竖排胶囊圆角不会变跑道形把预编辑和高亮裁掉，且描边内缩 1.0px 不越界
  const DisplayList& dl = session.Build(snap, ap, 2.0f, measurer, &pipe);
  float panel_radius = 0.0f;
  bool checked_stroke = false;
  for (const DrawCommand& c : dl.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kPanelFill) {
      panel_radius = c.radius;
      // 竖排时圆角不得大到 panel_w / 2（跑道形）
      CHECK(panel_radius < dl.panel_w * 0.35f);
    }
    if (c.kind == DrawOpKind::kStrokeRoundedRect) {
      checked_stroke = true;
      CHECK(std::fabs(c.stroke_width - 2.0f) < 1e-4f);
      // 2px 线宽内缩 1.0px，外沿刚好贴齐 panel_x / panel_y
      CHECK(std::fabs((c.rect.left - c.stroke_width * 0.5f) - dl.panel_x) < 1e-4f);
      CHECK(std::fabs((c.rect.top - c.stroke_width * 0.5f) - dl.panel_y) < 1e-4f);
    }
    if (c.kind == DrawOpKind::kDrawText) {
      CHECK(c.rect.left >= dl.panel_x);
      CHECK(c.rect.right <= dl.panel_x + dl.panel_w);
      CHECK(c.rect.top >= dl.panel_y);
      CHECK(c.rect.bottom <= dl.panel_y + dl.panel_h);
    }
  }
  CHECK(checked_stroke);
}

void TestBaselineAlignmentAndSkinOpsAndLayers() {
  using namespace suzu::render;
  RenderSession session;
  CandidateSnapshot snap;
  snap.highlighted = 0;
  snap.page_no = 0;
  snap.is_last_page = false;
  snap.candidates = {
      {"1", "Cand", "pinyin \xE2\x97\x87"},
      {"2", "Two", ""},
  };

  Appearance ap;
  ap.background_asset_id = 10;
  ap.background_img_w = 200;
  ap.background_img_h = 80;
  ap.background_mask_color = Rgba{0, 0, 0, 32};
  ap.frame_parts[static_cast<size_t>(FramePiece::kTop)] = FramePart{20, 32, 8, 1.0f, 0, 0, FrameEdge::kTile, false};
  ap.frame_parts[static_cast<size_t>(FramePiece::kTopLeft)] = FramePart{21, 8, 8, 1.0f, 0, 0, FrameEdge::kTile, false};
  ap.widget_asset_id = 42;
  ap.widget_img_w = 128;
  ap.widget_img_h = 128;
  ap.widget_height = 48.0f;

  // 给 label / candidate / comment 不同的高度和基线，验证三者按基线对齐
  TextMeasurer measurer = [](std::string_view s, TextRole role, float px, int) {
    if (role == TextRole::kLabel) return TextMetrics{16.0f, 14.0f, 11.0f};
    if (role == TextRole::kComment) return TextMetrics{30.0f, 12.0f, 9.0f};
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, 22.0f, 17.0f};
  };

  RenderPipelineConfig pipe;
  pipe.layers.push_back(LayerState{RenderLayer::kHighlight, BlendMode::kMultiply, 0.7f, true});

  const DisplayList& dl = session.Build(snap, ap, 1.0f, measurer, &pipe);
  bool saw_clip_push = false, saw_clip_pop = false, saw_bg = false;
  bool saw_edge_before_corner = false, saw_corner = false;
  bool saw_marker = false, saw_pager_prev = false, saw_pager_next = false;
  float label_base = -1, cand_base = -1, comment_base = -1;

  for (const DrawCommand& c : dl.commands) {
    if (c.kind == DrawOpKind::kPushRoundedClip) saw_clip_push = true;
    if (c.kind == DrawOpKind::kPopClip) saw_clip_pop = true;
    if (c.kind == DrawOpKind::kDrawBitmap && c.asset_id == 10) saw_bg = true;
    if (c.kind == DrawOpKind::kDrawBitmap && c.asset_id == 20 && !saw_corner) saw_edge_before_corner = true;
    if (c.kind == DrawOpKind::kDrawBitmap && c.asset_id == 21) saw_corner = true;
    if (c.kind == DrawOpKind::kDrawMarker) {
      saw_marker = true;
      CHECK(dl.TextOf(c) == "\xE2\x97\x87");
    }
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight) {
      CHECK(c.blend == BlendMode::kMultiply);
      CHECK(std::fabs(c.opacity - 0.7f) < 1e-4f);
    }
    if (c.kind == DrawOpKind::kDrawText && c.selected) {
      if (c.text_role == TextRole::kLabel) label_base = c.rect.top + 11.0f;
      if (c.text_role == TextRole::kCandidate) cand_base = c.rect.top + 17.0f;
      if (c.text_role == TextRole::kComment) comment_base = c.rect.top + 9.0f;
    }
    if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kPager) {
      if (dl.TextOf(c) == "<") { saw_pager_prev = true; CHECK(c.dim); }
      if (dl.TextOf(c) == ">") { saw_pager_next = true; CHECK(!c.dim); }
    }
  }
  CHECK(saw_clip_push && saw_clip_pop && saw_bg);
  CHECK(saw_edge_before_corner && saw_corner);
  CHECK(saw_marker && saw_pager_prev && saw_pager_next);
  CHECK(std::fabs(label_base - cand_base) < 1.1f);
  CHECK(std::fabs(comment_base - cand_base) < 1.1f);

  // Content 层关闭后不应产出任何文字或徽标指令
  pipe.layers.push_back(LayerState{RenderLayer::kContent, BlendMode::kNormal, 1.0f, false});
  const DisplayList& dl_no_content = session.Build(snap, ap, 1.0f, measurer, &pipe);
  for (const DrawCommand& c : dl_no_content.commands) {
    CHECK(c.kind != DrawOpKind::kDrawText && c.kind != DrawOpKind::kDrawMarker);
  }

  // TextOf uint32 溢出保护
  DrawCommand bad{};
  bad.text_offset = 0xFFFFFFFDu;
  bad.text_length = 10u;
  CHECK(dl.TextOf(bad).empty());
}

void TestClassicCornerRadiusAndLargeLabelBaseline() {
  using namespace suzu::render;
  RenderSession session;
  CandidateSnapshot snap;
  snap.highlighted = 0;
  snap.candidates = {{"1", "Cand", ""}, {"2", "Two", ""}};

  // 1) 经典模板圆角 16 在 16pt 1x 下不被单行高度压小，再大也不超过候选框高度的一半
  Appearance ap;
  ap.font_size = 16.0f;
  ap.corner_radius = 16.0f;
  TextMeasurer m1 = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px * 0.9f};
  };
  const DisplayList& dl16 = session.Build(snap, ap, 1.0f, m1);
  float r16 = 0.0f;
  for (const DrawCommand& c : dl16.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kPanelFill) r16 = c.radius;
  }
  CHECK(std::fabs(r16 - 16.0f) < 0.01f);

  ap.corner_radius = 24.0f;
  const DisplayList& dl24 = session.Build(snap, ap, 1.0f, m1);
  float r24 = 0.0f;
  for (const DrawCommand& c : dl24.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kPanelFill) r24 = c.radius;
  }
  CHECK(std::fabs(r24 - std::min(24.0f, dl24.panel_h * 0.5f)) < 0.01f && r24 > 16.0f);

  // 2) 标签字号 28pt 大于候选字号 12pt 时，基线对齐不得把标签顶出高亮块或面板
  Appearance ap_big;
  ap_big.font_size = 12.0f;
  ap_big.label_font_size = 28.0f;
  TextMeasurer m2 = [](std::string_view s, TextRole role, float px, int) {
    if (role == TextRole::kLabel) return TextMetrics{24.0f, 32.0f, 26.0f};
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, 15.0f, 12.0f};
  };
  const DisplayList& dl_big = session.Build(snap, ap_big, 1.0f, m2);
  RectF hl{};
  RectF lbl{};
  for (const DrawCommand& c : dl_big.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight) hl = c.rect;
    if (c.kind == DrawOpKind::kDrawText && c.selected && c.text_role == TextRole::kLabel) lbl = c.rect;
  }
  CHECK(lbl.top >= hl.top);
  CHECK(lbl.bottom <= hl.bottom);
  CHECK(lbl.top >= dl_big.panel_y);
}

SuzuRenderTextMetrics CMeasureThrow(void*, const char*, size_t, uint8_t, float, int32_t) {
  throw std::runtime_error("callback boom");
}

void TestCApiHardening() {
  CHECK(suzu_render_abi_version() == SUZU_RENDER_ABI_VERSION);
  SuzuRenderSession* s = suzu_render_session_create();
  CHECK(s != nullptr);

  SuzuRenderBuildConfig cfg{};
  suzu_render_default_config(&cfg);
  cfg.show_preedit = 1;
  cfg.dpi_scale = 1.5f;
  cfg.is_last_page = 0;

  SuzuRenderCandidate cands[2] = {
      {"1", "Hello", "ai \xE2\x97\x87"},
      {"2", "World", ""},
  };
  SuzuRenderFrameView view{};
  CHECK(suzu_render_build(s, &cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 1);
  CHECK(view.struct_size == sizeof(SuzuRenderFrameView));
  CHECK(view.abi_version == SUZU_RENDER_ABI_VERSION);
  CHECK(view.command_count >= 6);

  // 错误结构体版本/过小尺寸必须拒绝
  SuzuRenderBuildConfig bad_cfg = cfg;
  bad_cfg.abi_version = 999;
  CHECK(suzu_render_build(s, &bad_cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 0);
  SuzuRenderBuildConfig tiny_cfg = cfg;
  tiny_cfg.struct_size = 8;
  CHECK(suzu_render_build(s, &tiny_cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 0);

  // 前向兼容：模拟旧版 v1 最小结构体尺寸（缺失尾部 v1.1 扩展字段时安全回落默认值）
  SuzuRenderBuildConfig v1_cfg = cfg;
  v1_cfg.struct_size = static_cast<uint32_t>(SUZU_RENDER_BUILD_CONFIG_V1_MIN_SIZE);
  CHECK(suzu_render_build(s, &v1_cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 1);
  CHECK(view.command_count >= 6);

  // 完整 v1.1 外观字段（AI 徽标、九宫格花边、背景图、自定义阴影、自定义翻页符）
  SuzuRenderBuildConfig full_cfg{};
  suzu_render_default_config(&full_cfg);
  full_cfg.show_preedit = 1;
  full_cfg.show_ai_badge = 1;
  full_cfg.ai_badge_utf8 = "AI";
  full_cfg.pager_prev_utf8 = "\xE2\x80\xB9";
  full_cfg.pager_next_utf8 = "\xE2\x80\xBA";
  full_cfg.is_last_page = 0;
  full_cfg.decorations_enabled = 1;
  full_cfg.background_asset_id = 10;
  full_cfg.background_img_w = 120;
  full_cfg.background_img_h = 40;
  full_cfg.frame_parts[0] = SuzuRenderFramePart{20, 8, 8, 1.0f, 0, 0, 0, 0, {0, 0}};
  full_cfg.shadow_mode = 2;
  full_cfg.highlight_shadow = 1;
  CHECK(suzu_render_build(s, &full_cfg, "nihao", cands, 2, 0, CMeasure, nullptr, &view) == 1);
  bool saw_bg = false, saw_frame = false, saw_ai = false;
  for (size_t i = 0; i < view.command_count; ++i) {
    const SuzuRenderCommand& cmd = view.commands[i];
    if (cmd.kind == 3 && cmd.asset_id == 10) saw_bg = true;
    if (cmd.kind == 3 && cmd.asset_id == 20) saw_frame = true;
    if (cmd.kind == 2 && cmd.text_role == 5) saw_ai = true;
  }
  CHECK(saw_bg && saw_frame && saw_ai);

  // 四个角分开设，没设的跟随；不画选中底板时那条指令透明
  SuzuRenderBuildConfig round_cfg = cfg;
  round_cfg.corner_radius_pt = 8.0f, round_cfg.hl_corner_radius_pt = 4.0f;
  round_cfg.corners_pt[1] = 0.0f, round_cfg.hl_corners_pt[2] = 2.0f, round_cfg.show_highlight = 0;
  CHECK(suzu_render_build(s, &round_cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 1);
  bool panel_ok = false, hl_ok = false;
  for (size_t i = 0; i < view.command_count; ++i) {
    const SuzuRenderCommand& cmd = view.commands[i];
    if (cmd.kind != 0) continue;
    if (cmd.layer == 1) panel_ok = cmd.corners[0] == 12.0f && cmd.corners[1] == 0.0f && cmd.radius == 12.0f;
    if (cmd.layer == 3 && cmd.selected != 0) hl_ok = cmd.corners[0] == 6.0f && cmd.corners[2] == 3.0f && cmd.opacity == 0.0f;
  }
  CHECK(panel_ok && hl_ok);

  // 回调抛异常必须被 extern "C" 边界拦截返回 0，不能崩溃
  CHECK(suzu_render_build(s, &cfg, "hello", cands, 2, 0, CMeasureThrow, nullptr, &view) == 0);

  // resize_pbgra 缓冲区不足必须安全返回 0
  std::vector<uint8_t> src(4 * 4 * 4, 255);
  std::vector<uint8_t> small_dst(4, 0);
  CHECK(suzu_render_resize_pbgra(src.data(), 4, 4, 2, 2, 0.2f, small_dst.data(), small_dst.size()) == 0);
  std::vector<uint8_t> ok_dst(2 * 2 * 4, 0);
  CHECK(suzu_render_resize_pbgra(src.data(), 4, 4, 2, 2, 0.2f, ok_dst.data(), ok_dst.size()) == 1);

  suzu_render_session_destroy(s);
}

void TestHorizontalEmojiBaselineAndWrapAndMarkers() {
  using namespace suzu::render;
  RenderSession session;
  CandidateSnapshot snap;
  snap.preedit = "ni hao";
  snap.ai_badge = "\xE2\x9C\xA6 AI";
  snap.highlighted = 0;
  snap.candidates = {
      {"1", "Plain", "\xE2\x9D\x96\xE2\x97\x87\xEF\xB8\x8E"},
      {"2", "Emoji\xF0\x9F\x98\x80", "\xE2\x97\x88"},
  };

  Appearance ap;
  ap.orientation = LayoutOrientation::kHorizontal;
  ap.show_preedit = true;
  ap.show_ai_badge = true;
  ap.item_height = 24.0f;
  ap.item_padding_x = 8.0f;

  // 模拟横排里第 2 项含 Emoji（高度和 baseline 都比第 1 项大）
  TextMeasurer measurer = [](std::string_view s, TextRole role, float px, int) {
    if (role == TextRole::kCandidate && s.find("\xF0\x9F") != std::string_view::npos) {
      return TextMetrics{56.0f, 26.0f, 21.0f};
    }
    if (role == TextRole::kLabel) return TextMetrics{14.0f, 16.0f, 13.0f};
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, 19.0f, 15.0f};
  };

  const DisplayList& dl = session.Build(snap, ap, 1.0f, measurer);
  float base_plain = -1.0f, base_emoji = -1.0f;
  bool saw_combo_dim = false, saw_nested = false, saw_ai_badge = false;
  for (const DrawCommand& c : dl.commands) {
    if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kCandidate) {
      const std::string_view t = dl.TextOf(c);
      if (t == "Plain") base_plain = c.rect.top + 15.0f;
      if (t.find("\xF0\x9F") != std::string_view::npos) base_emoji = c.rect.top + 21.0f;
    }
    if (c.kind == DrawOpKind::kDrawMarker) {
      if (c.marker_kind == MarkerKind::kCombo && c.dim) saw_combo_dim = true;
      if (c.marker_kind == MarkerKind::kNested && !c.dim) saw_nested = true;
    }
    if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kAiBadge) {
      saw_ai_badge = true;
    }
  }
  CHECK(base_plain > 0.0f && base_emoji > 0.0f);
  CHECK(std::fabs(base_plain - base_emoji) <= 1.0f);
  CHECK(saw_combo_dim && saw_nested && saw_ai_badge);

  // 自定义标志按文字画：字号随倍数走，与候选文字同一条基线，宽度算进格子
  {
    CandidateSnapshot one;
    one.candidates.push_back(CandidateItem{"1", "Plain", "AI"});
    Appearance custom = ap;
    custom.show_preedit = false;
    custom.custom_marks = {"AI"};
    float size[2]{}, panel[2]{};
    for (int k = 0; k < 2; ++k) {
      custom.custom_mark_scale = k == 0 ? 1.0f : 1.5f;
      const DisplayList& d = session.Build(one, custom, 1.0f, measurer);
      panel[k] = static_cast<float>(d.panel_w);
      float text_top = -1.0f;
      for (const DrawCommand& c : d.commands) {
        CHECK(c.kind != DrawOpKind::kDrawText || c.text_role != TextRole::kComment);
        if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kCandidate) text_top = c.rect.top;
        if (c.kind != DrawOpKind::kDrawMarker) continue;
        CHECK(c.marker_kind == MarkerKind::kCustom && d.TextOf(c) == "AI");
        CHECK(std::fabs(c.rect.top - text_top) < 0.01f);   // 假字体的行高和基线都一样，顶边也就一样
        size[k] = c.font_size_px;
      }
    }
    CHECK(size[0] > 0.0f && std::fabs(size[1] - size[0] * 1.5f) < 0.01f && panel[1] >= panel[0]);
  }

  // 横排 max_width 自动换行
  Appearance wrap_ap = ap;
  wrap_ap.show_preedit = false;
  wrap_ap.max_width = 110.0f;
  const DisplayList& dl_wrap = session.Build(snap, wrap_ap, 1.0f, measurer);
  float y1 = -1.0f, y2 = -1.0f;
  for (const DrawCommand& c : dl_wrap.commands) {
    if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kCandidate) {
      if (y1 < 0.0f) y1 = c.rect.top;
      else y2 = c.rect.top;
    }
  }
  CHECK(y1 > 0.0f && y2 > y1 + 10.0f);
}

void TestStage4TemplatesMaterialsAndPostProcess() {
  using namespace suzu::render;
  RenderSession session;
  CandidateSnapshot snap;
  snap.highlighted = 0;
  snap.candidates = {{"1", "Alpha", ""}, {"2", "Beta", ""}};

  Appearance ap;
  ap.border_width = 1.0f;
  TextMeasurer m = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px * 0.9f};
  };

  // 1) CardGrid + 材质绑定 + 后处理透传
  RenderPipelineConfig pipe;
  pipe.render_template.kind = RenderTemplateKind::kCardGrid;
  MaterialSpec pmat{};
  pmat.id = 1;
  pmat.kind = MaterialKind::kLinearGradient;
  MaterialSpec hmat{};
  hmat.id = 2;
  hmat.kind = MaterialKind::kNoisePaper;
  pipe.materials = {pmat, hmat};
  PostProcessPass grain{};
  grain.kind = PostProcessKind::kPaperGrain;
  grain.intensity = 0.4f;
  pipe.post_passes = {grain};

  const DisplayList& dl_card = session.Build(snap, ap, 1.0f, m, &pipe);
  bool saw_panel_mat = false, saw_hl_mat = false, saw_unselected_card = false;
  for (const DrawCommand& c : dl_card.commands) {
    if (c.layer == RenderLayer::kPanelFill && c.material_id == 1) saw_panel_mat = true;
    if (c.layer == RenderLayer::kHighlight && c.selected && c.material_id == 2) saw_hl_mat = true;
    if (c.layer == RenderLayer::kHighlight && !c.selected && c.kind == DrawOpKind::kStrokeRoundedRect) {
      saw_unselected_card = true;
    }
  }
  CHECK(saw_panel_mat && saw_hl_mat && saw_unselected_card);
  // 选中框与卡片同圆角：沿用候选框圆角、单独指定、大到变成胶囊都一样
  for (const float corner : {-1.0f, 3.0f, 100.0f}) {
    Appearance round = ap;
    round.hl_corner_radius = corner;
    float selected = -1.0f, card = -1.0f;
    for (const DrawCommand& c : session.Build(snap, round, 1.0f, m, &pipe).commands) {
      if (c.layer != RenderLayer::kHighlight || c.kind != DrawOpKind::kFillRoundedRect) continue;
      (c.selected ? selected : card) = c.radius;
    }
    CHECK(selected >= 0.0f && selected == card);
  }
  CHECK(dl_card.post_passes.size() == 1);

  // 2) MinimalInline：无外框阴影与外边框，高亮变为底部细指示条，选中文字用强调色而非白底白字 hl_fg
  RenderPipelineConfig min_pipe;
  min_pipe.render_template.kind = RenderTemplateKind::kMinimalInline;
  const DisplayList& dl_min = session.Build(snap, ap, 1.0f, m, &min_pipe);
  bool saw_shadow = false, saw_border = false, saw_thin_bar = false, saw_sel_accent = false;
  for (const DrawCommand& c : dl_min.commands) {
    if (c.kind == DrawOpKind::kDrawShadow) saw_shadow = true;
    if (c.kind == DrawOpKind::kStrokeRoundedRect && c.layer == RenderLayer::kBorderFrame) saw_border = true;
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight && c.rect.Height() <= 4.0f) {
      saw_thin_bar = true;
    }
    if (c.kind == DrawOpKind::kDrawText && c.selected && c.text_role == TextRole::kCandidate) {
      saw_sel_accent = (c.color.r == ap.palette.hl_bg.r && c.color.g == ap.palette.hl_bg.g &&
                        c.color.b == ap.palette.hl_bg.b);
    }
  }
  CHECK(!saw_shadow && !saw_border && saw_thin_bar && saw_sel_accent);
}

// 横排卡片：没有 AI 标志时字也在卡片中间；竖排与别的模板仍按内容定宽
void TestCardTextCentered() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.highlighted = 0;
  snap.candidates = {{"1", "zhuan", ""}, {"2", "shuan", "\u25C7"}, {"3", "ka", ""}};
  TextMeasurer m = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px * 0.9f};
  };
  // 字的中心偏离卡片中心多少，正数为偏右
  auto offsets = [&](RenderTemplateKind kind, LayoutOrientation dir, bool subpixel = false) {
    RenderSession session;
    Appearance ap;
    ap.orientation = dir;
    ap.subpixel = subpixel;
    RenderPipelineConfig pipe;
    pipe.render_template.kind = kind;
    std::vector<float> out;
    float center = 0.0f;
    for (const DrawCommand& c : session.Build(snap, ap, 1.0f, m, &pipe).commands) {
      if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight) center = (c.rect.left + c.rect.right) * 0.5f;
      if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kCandidate) out.push_back((c.rect.left + c.rect.right) * 0.5f - center);
    }
    return out;
  };
  for (const bool subpixel : {false, true}) {  // Mac 用小数坐标
    const auto card = offsets(RenderTemplateKind::kCardGrid, LayoutOrientation::kHorizontal, subpixel);
    CHECK(card.size() == 3 && std::fabs(card[0]) <= 1.0f && std::fabs(card[2]) <= 1.0f);
    CHECK(card.size() == 3 && card[1] <= 1.0f);  // 有标志的不会偏右
  }
  CHECK(offsets(RenderTemplateKind::kClassicBar, LayoutOrientation::kHorizontal)[0] > 1.0f);

  snap.highlighted = -1;                      // 提示行：没有序号，也没有选中框
  snap.candidates = {{" ", "tip", ""}};
  RenderSession session;
  int texts = 0;
  for (const DrawCommand& c : session.Build(snap, Appearance(), 1.0f, m, nullptr).commands) {
    texts += c.kind == DrawOpKind::kDrawText && c.text_length > 0;
    CHECK(c.layer != RenderLayer::kHighlight && !(c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kLabel));
  }
  CHECK(texts == 1);
}

// 候选宽度从宽松到放不下一路试过去：选中框、文字和翻页箭头都不出面板，箭头也不压住候选
void TestRowsStayInsidePanel() {
  using namespace suzu::render;
  for (const RenderTemplateKind kind : {RenderTemplateKind::kClassicBar, RenderTemplateKind::kFloatingPill, RenderTemplateKind::kCardGrid}) {
    for (const bool more : {false, true}) {
      for (const float padding : {0.0f, 8.0f}) {
        for (const float cell : {0.0f, 14.0f}) {
          bool one_line = false, wrapped = false;
          for (float text_w = 40.0f; text_w <= 340.0f; text_w += 3.0f) {
            CandidateSnapshot snap;
            snap.is_last_page = !more;
            snap.highlighted = 2;
            snap.candidates = {{"", "x", ""}, {"", "x", ""}, {"", "x", ""}};
            Appearance ap;
            ap.show_preedit = false;
            ap.font_size = 24.0f;
            ap.padding_x = padding;
            ap.max_width = 400.0f;
            ap.pager_cell_width = cell;
            ap.shadow_mode = ShadowMode::kNone;
            RenderPipelineConfig pipe;
            pipe.render_template.kind = kind;
            RenderSession session;
            const DisplayList& dl = session.Build(snap, ap, 1.0f, [&](std::string_view, TextRole role, float, int) {
              return TextMetrics{role == TextRole::kCandidate ? text_w : 8.0f, 26.0f, 20.0f};
            }, &pipe);
            std::vector<RectF> arrows, items;
            for (const DrawCommand& c : dl.commands) {
              if (c.kind == DrawOpKind::kDrawText) (c.text_role == TextRole::kPager ? arrows : items).push_back(c.rect);
              if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight) items.push_back(c.rect);
            }
            CHECK(arrows.size() == (more ? 2u : 0u));
            for (const RectF& i : items) {
              CHECK(i.left >= 0.0f && i.right <= dl.panel_w && i.bottom <= dl.panel_h);
              for (const RectF& a : arrows) CHECK(a.left >= i.right || a.top >= i.bottom || a.bottom <= i.top);
            }
            for (const RectF& a : arrows) CHECK(a.left >= 0.0f && a.right <= dl.panel_w && a.bottom <= dl.panel_h);
            const bool single = dl.cells.front().top == dl.cells.back().top;
            CHECK(!single || !wrapped);  // 变宽之后不会又挤回一行
            (single ? one_line : wrapped) = true;
          }
          CHECK(one_line && wrapped);
        }
      }
    }
  }
}

// Mac 横向滚动：看不见的卡片不画，露出一部分的裁到列表范围
void TestScrolledCardsAreClipped() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.highlighted = 4;
  snap.is_last_page = false;
  for (int i = 0; i < 6; ++i) snap.candidates.push_back({"", "x", ""});
  Appearance ap;
  ap.show_preedit = false;
  ap.subpixel = ap.overflow_scroll = true;
  ap.max_width = 300.0f;
  ap.pager_cell_width = 12.0f;
  RenderPipelineConfig pipe;
  pipe.render_template.kind = RenderTemplateKind::kCardGrid;
  for (const float scroll : {0.0f, 200.0f, 9999.0f}) {
    ap.scroll_x = scroll;
    RenderSession session;
    const DisplayList& dl = session.Build(snap, ap, 2.0f, [](std::string_view, TextRole role, float, int) {
      return TextMetrics{role == TextRole::kCandidate ? 200.0f : 8.0f, 40.0f, 30.0f};
    }, &pipe);
    int cards = 0;
    for (const DrawCommand& c : dl.commands) {
      if (c.layer != RenderLayer::kHighlight || c.selected) continue;
      ++cards;
      CHECK(c.rect.left >= dl.viewport.left && c.rect.right <= dl.viewport.right && c.rect.Width() > 0.0f);
    }
    int visible = 0;
    for (int i = 0; i < 6; ++i) {
      if (i != snap.highlighted && dl.cells[i].right > dl.viewport.left && dl.cells[i].left < dl.viewport.right) ++visible;
    }
    CHECK(dl.cells.size() == 6 && visible > 0 && visible < 5);
    CHECK(cards == visible * 2);  // 每张卡片一块底、一圈描边
  }
}

// 横排卡片默认在右边空出与序号等宽的地方；主题要求紧凑时去掉，有 AI 标记的那格不变
void TestCompactCards() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.is_last_page = true;
  for (int i = 0; i < 3; ++i) snap.candidates.push_back({"1", "x", ""});
  RenderPipelineConfig pipe;
  pipe.render_template.kind = RenderTemplateKind::kCardGrid;
  const auto width = [&](float compact, LayoutOrientation way) {
    Appearance ap;
    ap.show_preedit = false, ap.subpixel = true, ap.label_gap = 0.0f, ap.card_compact = compact, ap.orientation = way;
    RenderSession session;
    return session.Build(snap, ap, 2.0f, [](std::string_view, TextRole role, float, int) {
      return TextMetrics{role == TextRole::kCandidate ? 100.0f : role == TextRole::kLabel ? 26.0f : 0.0f, 40.0f, 30.0f};
    }, &pipe).cells[0].Width();
  };
  CHECK(width(0.0f, LayoutOrientation::kHorizontal) - width(1.0f, LayoutOrientation::kHorizontal) == 26.0f);
  CHECK(width(0.0f, LayoutOrientation::kVertical) == width(1.0f, LayoutOrientation::kVertical));
}

void TestHitRegions() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.preedit = "ni hao";
  snap.ai_badge = "AI";
  snap.highlighted = 1;
  snap.is_last_page = false;
  snap.candidates = {{"1", "你好", ""}, {"2", "拟好", "\xE2\x97\x87"}, {"3", "泥嚎", ""}};
  Appearance ap;
  ap.show_preedit = true;
  ap.show_ai_badge = true;
  ap.show_pager = true;
  auto measure = [](std::string_view t, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(t.size()) * px * 0.3f, px * 1.2f, px};
  };
  RenderSession session;
  const DisplayList& dl = session.Build(snap, ap, 1.5f, measure);
  const std::vector<HitRegion> hits = CollectHitRegions(dl);
  CHECK(!hits.empty() && hits.front().kind == HitKind::kPanel);
  int n[11] = {};
  RectF highlight{};
  for (const HitRegion& h : hits) {
    ++n[static_cast<int>(h.kind)];
    CHECK(!h.rect.Empty());
    if (h.kind == HitKind::kHighlight) highlight = h.rect;
    // 选中候选的内容都在选中框里，且排在它后面
    if (h.selected && h.kind != HitKind::kHighlight) {
      CHECK(!highlight.Empty() && h.rect.left >= highlight.left && h.rect.right <= highlight.right);
    }
  }
  CHECK(n[0] == 0 && n[1] == 1 && n[2] == 1 && n[3] == 2 && n[4] == 1 && n[5] == 3 && n[6] + n[10] == 1);
  CHECK(n[7] == 1 && n[8] == 1 && n[9] == 2);
  CHECK(CollectHitRegions(DisplayList{}).empty());
}

// 每种文字、每个容器的基础属性：单独设的生效，没设的跟随
void TestElementStyles() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.preedit = "pin yin";
  snap.ai_badge = "AI";
  for (const char* t : {"aaaa", "bbbb", "cccc", "dddd"}) snap.candidates.push_back({"", t, "zhu \xE2\x97\x87"});
  snap.is_last_page = false;
  Appearance ap;
  ap.shadow_mode = ShadowMode::kNone;
  ap.show_preedit = true;
  ap.item_height = 30;
  ap.vertical_pager_inline = true;
  const auto measure = [](std::string_view t, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(t.size()) * px * 0.5f, px * 1.25f, px};
  };
  RenderSession session;
  const auto build = [&](const Appearance& a) { return session.Build(snap, a, 1.0f, measure); };
  const auto text = [](const DisplayList& l, TextRole role, bool selected = false) {
    for (const DrawCommand& c : l.commands) if (c.kind == DrawOpKind::kDrawText && c.text_role == role && c.selected == selected) return c;
    return DrawCommand{};
  };
  const auto marker = [](const DisplayList& l, bool selected) {
    for (const DrawCommand& c : l.commands) if (c.kind == DrawOpKind::kDrawMarker && c.selected == selected) return c;
    return DrawCommand{};
  };
  const auto highlight = [](const DisplayList& l) {
    for (const DrawCommand& c : l.commands) if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight && c.selected) return c;
    return DrawCommand{};
  };
  for (const LayoutOrientation dir : {LayoutOrientation::kHorizontal, LayoutOrientation::kVertical}) {
    ap.orientation = dir;
    const DisplayList base = build(ap);
    // 写出跟随的值，结果一样
    Appearance same = ap;
    same.padding_left = same.padding_right = ap.padding_x, same.padding_top = same.padding_bottom = ap.padding_y;
    same.item_padding_left = same.item_padding_right = ap.item_padding_x * 0.5f;
    same.preedit_gap = same.line_gap = ap.row_gap, same.ai_badge_gap = 12;
    same.highlight_font_size = same.preedit_font_size = same.ai_badge_font_size = ap.font_size;
    same.comment_weight = same.preedit_weight = same.ai_badge_weight = ap.font_weight;
    same.hl_corner_radius = ap.corner_radius, same.hl_height = 30;
    const DisplayList again = build(same);
    CHECK(again.panel_w == base.panel_w && again.panel_h == base.panel_h && again.commands.size() == base.commands.size());
    for (size_t i = 0; i < base.commands.size(); ++i) {
      const DrawCommand &a = base.commands[i], &b = again.commands[i];
      CHECK(a.rect.left == b.rect.left && a.rect.top == b.rect.top && a.rect.right == b.rect.right && a.rect.bottom == b.rect.bottom);
      CHECK(a.radius == b.radius && a.font_size_px == b.font_size_px && a.font_weight == b.font_weight);
    }

    // 四边的留白各管各的
    Appearance pads = ap;
    pads.padding_left = 30, pads.padding_bottom = 20;
    const DisplayList p = build(pads);
    CHECK(p.panel_w == base.panel_w + 18 && p.panel_h == base.panel_h + 12);
    CHECK(text(p, TextRole::kPreedit).rect.left == text(base, TextRole::kPreedit).rect.left + 18);
    CHECK(text(p, TextRole::kLabel).rect.top == text(base, TextRole::kLabel).rect.top);
    CHECK(text(p, TextRole::kAiBadge).rect.right == text(base, TextRole::kAiBadge).rect.right + 18);

    // 选中项：左边单独留白，高度和圆角各用各的，仍在格子里居中
    Appearance hl = ap;
    hl.item_padding_left = 16, hl.hl_height = 20, hl.hl_corner_radius = 3;
    const DisplayList h = build(hl);
    CHECK(highlight(h).rect.Height() == 20 && highlight(h).radius == 3);
    CHECK(highlight(h).rect.top + highlight(h).rect.bottom == highlight(base).rect.top + highlight(base).rect.bottom);
    CHECK(text(h, TextRole::kLabel, true).rect.left - highlight(h).rect.left == 16 && h.cells[0].Height() == base.cells[0].Height());

    // 比行高时每一行都撑高，拼音行不变；底板藏起来时不撑
    Appearance tall = ap;
    tall.hl_height = 44;
    const DisplayList up = build(tall);
    CHECK(highlight(up).rect.Height() == 44 && up.cells[0].Height() == 44 && up.cells[1].Height() == 44);
    CHECK(text(up, TextRole::kPreedit).rect.top == text(base, TextRole::kPreedit).rect.top);
    tall.show_highlight = false;
    CHECK(build(tall).panel_h == base.panel_h);

    // 拼音行与候选的间距只推开候选
    Appearance gap = ap;
    gap.preedit_gap = 16;
    const DisplayList g = build(gap);
    CHECK(g.panel_h == base.panel_h + 10 && text(g, TextRole::kPreedit).rect.top == text(base, TextRole::kPreedit).rect.top);
    CHECK(text(g, TextRole::kLabel).rect.top == text(base, TextRole::kLabel).rect.top + 10);

    // 拼音行、AI 状态、翻页箭头的平移和字号、字重
    Appearance own = ap;
    own.preedit_font_size = 12, own.preedit_weight = 700, own.preedit_offset_x = 4;
    own.ai_badge_font_size = 10, own.ai_badge_weight = 300, own.ai_badge_offset_y = 3;
    own.pager_offset_x = -2, own.pager_offset_y = 5;
    own.comment_weight = 800, own.highlight_font_size = 20;
    own.palette.hl_label = Rgba{1, 0, 0, 255}, own.palette.hl_comment = Rgba{2, 0, 0, 255}, own.palette.hl_marker = Rgba{3, 0, 0, 255};
    const DisplayList o = build(own);
    CHECK(text(o, TextRole::kPreedit).font_size_px == 12 && text(o, TextRole::kPreedit).font_weight == 700);
    CHECK(text(o, TextRole::kPreedit).rect.left == text(base, TextRole::kPreedit).rect.left + 4);
    CHECK(text(o, TextRole::kAiBadge).font_size_px == 10 && text(o, TextRole::kAiBadge).font_weight == 300);
    CHECK(text(o, TextRole::kComment).font_weight == 800 && marker(o, false).font_weight == 800);
    CHECK(text(o, TextRole::kCandidate, true).font_size_px == 20 && text(o, TextRole::kCandidate).font_size_px == ap.font_size);
    CHECK(text(o, TextRole::kLabel, true).color.r == 1 && text(o, TextRole::kComment, true).color.r == 2 && marker(o, true).color.r == 3);
    CHECK(text(o, TextRole::kLabel).color.r == text(base, TextRole::kLabel).color.r && marker(o, false).color.r == marker(base, false).color.r);
    own.pager_offset_x = own.pager_offset_y = own.ai_badge_offset_y = 0;
    const DisplayList q = build(own);
    CHECK(text(o, TextRole::kPager).rect.left == text(q, TextRole::kPager).rect.left - 2 && text(o, TextRole::kPager).rect.top == text(q, TextRole::kPager).rect.top - 5);
    CHECK(text(o, TextRole::kAiBadge).rect.top == text(q, TextRole::kAiBadge).rect.top - 3);
  }
  // 换行的行距
  ap.orientation = LayoutOrientation::kHorizontal;
  ap.max_width = 200;
  const int before = build(ap).panel_h;
  ap.line_gap = ap.row_gap + 7;
  const int lines = static_cast<int>(build(ap).panel_h - before) / 7;
  CHECK(lines >= 1 && build(ap).panel_h == before + lines * 7);
  // AI 标记单独算一个元素
  int markers = 0;
  for (const HitRegion& r : CollectHitRegions(build(ap))) markers += r.kind == HitKind::kMarker;
  CHECK(markers == 4);
}

// Mac 口径：半像素排版、翻页格、提示行在下、横向滚动
void TestPlatformMetrics() {
  using namespace suzu::render;
  CandidateSnapshot snap;
  snap.preedit = "hint";
  for (const char* t : {"aaaa", "bbbb", "cccc", "dddd"}) snap.candidates.push_back({"", t, "\xE2\x97\x87"});
  snap.is_last_page = false;
  Appearance ap;
  ap.shadow_mode = ShadowMode::kNone;
  ap.border_width = 0;
  ap.item_height = 25;
  ap.padding_x = 5;
  ap.padding_y = 3;
  ap.item_gap = 3;
  ap.row_gap = 2;
  ap.label_gap = 0;
  ap.label_suffix = " ";
  ap.show_preedit = ap.preedit_below = true;
  ap.preedit_height = 18;
  ap.preedit_padding_x = 4;
  ap.pager_cell_width = 20;
  ap.secondary_opacity = 0.5f;
  ap.subpixel = ap.comment_verbatim = ap.item_height_fixed = ap.overflow_scroll = true;
  const auto measure = [](std::string_view t, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(t.size()) * px * 0.31f, px * 3.0f, px * 2.0f};
  };
  RenderSession session;
  const DisplayList wide = session.Build(snap, ap, 2.0f, measure);
  // 文字再高，格子也是固定的 25 dp；提示行在下面
  CHECK(wide.panel_h == 2 * (3 + 25 + 2 + 18 + 3));
  // 选中底板比固定的行高还高时，格子跟着它，提示行不变
  {
    Appearance tall = ap;
    tall.hl_height = 40;
    CHECK(session.Build(snap, tall, 2.0f, measure).panel_h == 2 * (3 + 40 + 2 + 18 + 3));
    tall.hl_height = 20;
    CHECK(session.Build(snap, tall, 2.0f, measure).panel_h == wide.panel_h);
  }
  CHECK(std::fabs(wide.viewport.Width() - wide.rows_w) <= 1.0f);
  CHECK(std::fabs(wide.panel_w - (wide.rows_w + 2 * (5 + 46 + 5))) <= 1.0f);
  // 翻页格的间距只加宽右侧
  ap.pager_spacing = 10;
  CHECK(std::fabs(session.Build(snap, ap, 2.0f, measure).panel_w - wide.panel_w - 16) <= 1.0f);
  ap.pager_spacing = 2;
  // 翻页箭头的字号、字重、颜色各用各的；抬高只动箭头
  {
    const auto arrow = [&](const Appearance& a) {
      for (const DrawCommand& c : session.Build(snap, a, 2.0f, measure).commands) {
        if (c.kind == DrawOpKind::kDrawText && c.text_role == TextRole::kPager) return c;
      }
      return DrawCommand{};
    };
    const DrawCommand base = arrow(ap);
    CHECK(base.font_size_px == ap.label_font_size * 2 && base.font_weight == ap.label_weight);
    CHECK(base.color.r == ap.palette.label.r && base.color.b == ap.palette.label.b);
    Appearance own = ap;
    own.pager_font_size = 20;
    own.pager_weight = 700;
    own.palette.pager = Rgba{1, 2, 3, 255};
    const DrawCommand set = arrow(own);
    CHECK(set.font_size_px == 40 && set.font_weight == 700 && set.color.r == 1 && set.color.b == 3);
    own.pager_lift = 3;
    CHECK(std::fabs(set.rect.top - arrow(own).rect.top - 6) <= 1.0f);
    // 竖排贴在最后一行右侧时也留够两格
    own.orientation = LayoutOrientation::kVertical;
    own.vertical_pager_inline = true;
    own.pager_spacing = 24;
    CandidateSnapshot one = snap;
    one.preedit.clear();
    one.candidates.resize(1);
    one.highlighted = 0;
    float text_right = 0, arrow_left = 1e6f;
    for (const DrawCommand& c : session.Build(one, own, 2.0f, measure).commands) {
      if (c.kind != DrawOpKind::kDrawText) continue;
      if (c.text_role == TextRole::kPager) arrow_left = std::min(arrow_left, c.rect.left);
      else text_right = std::max(text_right, c.rect.right);
    }
    CHECK(text_right > 0 && text_right < arrow_left);
  }
  // 序号、文字、注释、标记各移各的，别的都不动
  for (const bool subpixel : {true, false}) {
    Appearance still = ap;
    still.subpixel = subpixel;
    still.comment_verbatim = false;
    CandidateSnapshot marked = snap;
    marked.candidates[0].comment = "zhu shi \xE2\x97\x87";
    const DisplayList before = session.Build(marked, still, 2.0f, measure);
    Appearance moved = still;
    moved.label_offset_x = 3, moved.label_offset_y = 2;
    moved.text_offset_x = -4;
    moved.comment_offset_y = -5;
    moved.badge_shift_x = 1, moved.badge_offset_y = 1;
    const DisplayList after = session.Build(marked, moved, 2.0f, measure);
    CHECK(before.panel_w == after.panel_w && before.panel_h == after.panel_h && before.commands.size() == after.commands.size());
    int labels = 0, words = 0, notes = 0;
    for (size_t i = 0; i < before.commands.size(); ++i) {
      const DrawCommand &a = before.commands[i], &b = after.commands[i];
      float dx = 0, dy = 0;
      const bool text = a.kind == DrawOpKind::kDrawText;
      if (text && a.text_role == TextRole::kLabel) dx = 6, dy = -4, ++labels;
      if (text && a.text_role == TextRole::kCandidate) dx = -8, ++words;
      if (text && a.text_role == TextRole::kComment) dy = 10, ++notes;
      if (a.kind == DrawOpKind::kDrawMarker) dx = 2, dy = -2, ++notes;
      CHECK(std::fabs(b.rect.left - a.rect.left - dx) < 0.01f && std::fabs(b.rect.right - a.rect.right - dx) < 0.01f);
      CHECK(std::fabs(b.rect.top - a.rect.top - dy) < 0.01f && std::fabs(b.rect.bottom - a.rect.bottom - dy) < 0.01f);
    }
    CHECK(labels == 4 && words == 4 && notes >= 2);
  }
  int markers = 0, pagers = 0;
  RectF highlight{};
  for (const DrawCommand& c : wide.commands) {
    if (c.kind == DrawOpKind::kDrawMarker) ++markers;
    if (c.kind != DrawOpKind::kDrawText) {
      if (c.layer == RenderLayer::kHighlight) highlight = c.rect;
      continue;
    }
    if (c.text_role == TextRole::kPager) {
      ++pagers;
      CHECK(c.rect.left > wide.viewport.right && c.rect.right < wide.panel_w);
    }
    if (c.text_role == TextRole::kPreedit) CHECK(c.rect.left == 2 * (5 + 4) && c.rect.top + c.rect.bottom > wide.panel_h);
    if (c.text_role == TextRole::kLabel) CHECK(wide.TextOf(c).back() == ' ' && c.color.a == (c.selected ? 128 : 255));
  }
  CHECK(markers == 0 && pagers == 2);
  CHECK(wide.cells.size() == 4 && wide.cells[0].left == highlight.left && wide.cells[0].right == highlight.right);
  CHECK(wide.cells[1].left == wide.cells[0].right + 6);
  CHECK(highlight.Height() == 50.0f && std::fmod(highlight.Width(), 2.0f) == 0.0f);

  // 放不下时不换行：滚到头为止，选中框不越出可见范围
  ap.max_width = 120;
  ap.scroll_x = 1e6f;
  snap.highlighted = 3;
  const DisplayList& narrow = session.Build(snap, ap, 2.0f, measure);
  CHECK(narrow.panel_w == 240 && narrow.panel_h == wide.panel_h);
  CHECK(narrow.rows_w == wide.rows_w && narrow.rows_w > narrow.viewport.Width());
  for (const DrawCommand& c : narrow.commands) {
    if (c.layer != RenderLayer::kHighlight) continue;
    CHECK(c.rect.left >= narrow.viewport.left && std::fabs(c.rect.right - narrow.viewport.right) < 0.5f);
  }
}

}  // namespace

void RunSceneMotionTests();
void RunRedrawTests();
int RunScenePartsTests();

int main() {
  TestCommentSplitAndInvalidUtf8();
  TestSkinGeom();
  TestImageOpsLinearPremul();
  TestVerticalPillNoOverflowAndStrokeInset();
  TestBaselineAlignmentAndSkinOpsAndLayers();
  TestClassicCornerRadiusAndLargeLabelBaseline();
  TestCApiHardening();
  TestHorizontalEmojiBaselineAndWrapAndMarkers();
  TestStage4TemplatesMaterialsAndPostProcess();
  TestCardTextCentered();
  TestRowsStayInsidePanel();
  TestScrolledCardsAreClipped();
  TestHitRegions();
  TestCompactCards();
  TestElementStyles();
  TestPlatformMetrics();
  RunSceneTests();
  RunSceneMotionTests();
  RunRedrawTests();
  g_failed += RunScenePartsTests();
  RunStrokeTests();
  RunTextStyleTests();
  RunAppearanceTests();
  if (g_failed == 0) {
    std::cout << "suzu_render_tests: ALL PASSED\n";
    return 0;
  }
  std::cerr << "suzu_render_tests: " << g_failed << " failure(s)\n";
  return 1;
}
