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

namespace {

int g_failed = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n"; \
      ++g_failed;                                                                \
    }                                                                            \
  } while (0)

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

  // 1) 经典模板圆角 16 在 16pt 1x 下不被单行高度压小，超过 16 封顶 16（与 Windows 一致）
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
  CHECK(std::fabs(r24 - 16.0f) < 0.01f);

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

SuzuRenderTextMetrics CMeasure(void*, const char*, size_t len, uint8_t, float px, int32_t) {
  return SuzuRenderTextMetrics{static_cast<float>(len) * px * 0.5f, px * 1.2f, px * 0.9f};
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
  auto offsets = [&](RenderTemplateKind kind, LayoutOrientation dir) {
    RenderSession session;
    Appearance ap;
    ap.orientation = dir;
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
  const auto card = offsets(RenderTemplateKind::kCardGrid, LayoutOrientation::kHorizontal);
  CHECK(card.size() == 3 && std::fabs(card[0]) <= 1.0f && std::fabs(card[2]) <= 1.0f);
  CHECK(card.size() == 3 && card[1] <= 1.0f);  // 有标志的不会偏右
  CHECK(offsets(RenderTemplateKind::kClassicBar, LayoutOrientation::kHorizontal)[0] > 1.0f);
}

// ---- 场景渲染 ----

suzu::render::Scene MakeScene() {
  using namespace suzu::render;
  Scene s;
  s.width = 400;
  s.height = 160;
  SceneElement panel{};
  panel.rect = RectF{20, 20, 380, 140};
  panel.corner = 16;
  panel.material.base = LinearColor{0.2f, 0.2f, 0.2f};
  panel.material.roughness = 1.0f;
  s.elements.push_back(panel);
  SceneElement lamp{};
  lamp.rect = RectF{40, 60, 120, 100};
  lamp.corner = 20;
  lamp.material.thickness = 16;
  lamp.material.emission = LinearColor{0.0f, 0.6f, 0.8f};
  s.elements.push_back(lamp);
  return s;
}

int PixelAt(const suzu::render::Scene& s, const std::vector<uint8_t>& px, int x, int y, int channel) {
  return px[(static_cast<size_t>(y) * s.width + x) * 4 + channel];
}

void TestSceneEmitterLightsSurroundings() {
  using namespace suzu::render;
  Scene s = MakeScene();
  SceneRenderer r;
  std::vector<uint8_t> px;
  CHECK(r.Render(s, px));
  // 光从发光形状的边缘向外单调衰减，且只有青色
  const int near_b = PixelAt(s, px, 124, 80, 0), mid_b = PixelAt(s, px, 140, 80, 0), far_b = PixelAt(s, px, 300, 80, 0);
  CHECK(near_b > mid_b && mid_b > far_b);
  CHECK(PixelAt(s, px, 124, 80, 2) <= 1);
  CHECK(PixelAt(s, px, 2, 2, 3) == 0);

  // 发光体移走，光跟着走
  s.elements[1].rect = RectF{260, 60, 340, 100};
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 124, 80, 0) < near_b / 2 && PixelAt(s, px, 256, 80, 0) > mid_b);

  // 与闭式解对照：发光面远大于高度时可视为半无限平面
  Scene big;
  big.width = 800;
  big.height = 800;
  SceneElement floor{};
  floor.rect = RectF{0, 0, 800, 800};
  floor.material.base = LinearColor{0.5f, 0.5f, 0.5f};
  SceneElement half{};
  half.rect = RectF{0, 0, 400, 800};
  half.material.thickness = 20;
  half.material.emission = LinearColor{0.8f, 0.8f, 0.8f};
  big.elements = {floor, half};
  CHECK(r.Render(big, px));
  const float at_edge = ToLinear(Rgba{static_cast<uint8_t>(PixelAt(big, px, 402, 400, 2)), 0, 0, 255}).r;
  // 半无限朗伯面光源、水平距离 d、高度 h：E = L/2 * (1 - d/sqrt(d²+h²))。
  // 发光面边缘亮度约为中心的 0.72（见 RasterElement 的厚度衰减）。
  const float edge_l = 0.8f * 0.72f;
  const float expect = 0.5f * edge_l * 0.5f * (1.0f - 2.5f / std::sqrt(2.5f * 2.5f + 400.0f));
  CHECK(std::fabs(at_edge - expect) < expect * 0.12f);
  const float at_20 = ToLinear(Rgba{static_cast<uint8_t>(PixelAt(big, px, 420, 400, 2)), 0, 0, 255}).r;
  const float expect_20 = 0.5f * edge_l * 0.5f * (1.0f - 20.5f / std::sqrt(20.5f * 20.5f + 400.0f));
  std::cout << "area light vs closed form: " << at_edge << "/" << expect << ", " << at_20 << "/" << expect_20 << "\n";
  CHECK(std::fabs(at_20 - expect_20) < expect_20 * 0.20f);
}

void TestSceneCacheAndShadow() {
  using namespace suzu::render;
  Scene s = MakeScene();
  s.elements[0].elevation = 10;
  SceneLight l{};
  l.position = Vec3{100, -100, 120};
  l.color = LinearColor{1, 1, 1};
  s.lights.push_back(l);
  SceneRenderer r;
  std::vector<uint8_t> a, b, fresh;
  CHECK(r.Render(s, a) && r.LastFrameRebaked());
  s.lights[0].position.x = 300;  // 只动灯：不重算几何，结果与全新渲染一致
  CHECK(r.Render(s, b) && !r.LastFrameRebaked());
  SceneRenderer other;
  CHECK(other.Render(s, fresh) && fresh == b && a != b);
  // 灯在上方，投影落在下方
  CHECK(PixelAt(s, b, 200, 143, 3) > PixelAt(s, b, 200, 16, 3));
  s.elements[0].material.roughness = 0.2f;
  CHECK(r.Render(s, b) && r.LastFrameRebaked());
  s.width = 0;
  CHECK(!r.Render(s, b));
}

// 没有灯：颜色与底色完全相同，投影向下；金属上亮下暗，换材质会重画
void TestSceneWithoutLights() {
  using namespace suzu::render;
  Scene s = MakeScene();
  s.elements.pop_back();
  s.ambient = LinearColor{1, 1, 1};
  SceneRenderer r;
  std::vector<uint8_t> px;
  for (const Rgba c : {Rgba{252, 252, 253, 255}, Rgba{30, 31, 36, 255}, Rgba{59, 76, 118, 255}}) {
    s.elements[0].material.base = ToLinear(c);
    CHECK(r.Render(s, px));
    CHECK(PixelAt(s, px, 200, 80, 2) == c.r && PixelAt(s, px, 200, 80, 1) == c.g && PixelAt(s, px, 200, 80, 0) == c.b);
    CHECK(PixelAt(s, px, 200, 145, 3) == 0);
  }
  s.elements[0].elevation = 8;
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 200, 145, 3) > 20 && PixelAt(s, px, 200, 145, 3) > PixelAt(s, px, 200, 15, 3));
  CHECK(SceneElementMargin(s.elements[0], s.lights) >= 8.0f);
  // 留边足够：投影在算出的范围外已经消失
  const int below = 140 + static_cast<int>(SceneElementMargin(s.elements[0], s.lights));
  CHECK(below < s.height && PixelAt(s, px, 200, below, 3) == 0);

  s.elements[0].material.metal = 1.0f;
  CHECK(r.Render(s, px) && r.LastFrameRebaked());
  CHECK(PixelAt(s, px, 200, 30, 0) > PixelAt(s, px, 200, 130, 0) + 25);
}

void TestSceneOverlays() {
  using namespace suzu::render;
  Scene s = MakeScene();
  s.elements.resize(1);
  SceneRenderer r;
  std::vector<uint8_t> plain, px;
  CHECK(r.Render(s, plain));

  // 描边只在边缘，流动时不重算几何
  SceneOutline& o = s.elements[0].outline;
  o.width = 2;
  o.count = 2;
  o.colors[0] = Rgba{255, 0, 0, 255};
  o.colors[1] = Rgba{0, 0, 255, 255};
  CHECK(r.Render(s, px) && !r.LastFrameRebaked());
  CHECK(PixelAt(s, px, 21, 80, 2) > 240 && PixelAt(s, px, 378, 80, 0) > 240);
  CHECK(PixelAt(s, px, 200, 80, 0) == PixelAt(s, plain, 200, 80, 0));
  o.angle = 3.14159265f;
  CHECK(r.Render(s, px) && !r.LastFrameRebaked());
  CHECK(PixelAt(s, px, 21, 80, 0) > 240 && PixelAt(s, px, 378, 80, 2) > 240);
  o = {};

  // 环：上半圈被形状挡住，下半圈压在形状上；形状之外两半圈都看得见
  SceneRing ring{};
  ring.x = 200, ring.y = 80, ring.rx = 190, ring.ry = 40, ring.width = 4;
  ring.color = Rgba{0, 255, 0, 255};
  s.rings.push_back(ring);
  CHECK(r.Render(s, px) && !r.LastFrameRebaked());
  CHECK(PixelAt(s, px, 200, 40, 1) == PixelAt(s, plain, 200, 40, 1));
  CHECK(PixelAt(s, px, 200, 120, 1) > 240);
  CHECK(PixelAt(s, px, 10, 76, 3) > 200 && PixelAt(s, px, 10, 84, 3) > 200);
  // 刻度与拖尾
  s.rings[0].count = 4, s.rings[0].radial = 20, s.rings[0].start = 1.5707963f;
  CHECK(r.Render(s, px) && PixelAt(s, px, 200, 112, 1) > 240 && PixelAt(s, px, 100, 115, 1) < 100);
  s.rings[0] = ring;
  s.rings[0].start = 1.5707963f, s.rings[0].arc = 0.6f, s.rings[0].trail = 1.0f;
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 202, 120, 1) > 200 && PixelAt(s, px, 195, 120, 1) < 60);  // 拖在运动方向的后面
  s.rings.clear();

  // 光斑垫在形状后面；不动的那部分缓存与重新合成一致
  SceneHalo halo{};
  halo.x = 380, halo.y = 80, halo.rx = halo.ry = 40;
  halo.color = Rgba{255, 0, 0, 255};
  s.halos.push_back(halo);
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 382, 80, 3) > 200 && PixelAt(s, px, 370, 80, 2) == PixelAt(s, plain, 370, 80, 2));
  std::vector<uint8_t> again;
  CHECK(r.Render(s, again) && again == px);
  s.halos[0].x = 384;
  CHECK(r.Render(s, again) && again != px);
  s.halos.clear();
  CHECK(r.Render(s, px) && px == plain);

  // 渐变与点阵
  SurfaceMaterial& m = s.elements[0].material;
  s.ambient = LinearColor{1, 1, 1};
  m.gradient = true;
  m.base = LinearColor{0.8f, 0.0f, 0.0f};
  m.base_end = LinearColor{0.0f, 0.0f, 0.8f};
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 30, 80, 2) > PixelAt(s, px, 30, 80, 0) + 100 && PixelAt(s, px, 370, 80, 0) > PixelAt(s, px, 370, 80, 2) + 100);
  m.gradient = false;
  m.base = LinearColor{0.05f, 0.05f, 0.05f};
  m.dot_spacing = 20, m.dot_radius = 2, m.dot_strength = 0.4f;
  CHECK(r.Render(s, px));
  CHECK(PixelAt(s, px, 210, 90, 1) > PixelAt(s, px, 200, 80, 1) + 40);
}

void PutU32(std::string& s, uint32_t v) {
  for (int i = 0; i < 4; ++i) s += static_cast<char>((v >> (8 * i)) & 0xFF);
}

// 一个朝向观察者的红色三角形，copies 为叠放几份
std::string MakeGlb(uint32_t count, const std::string& material_extra = "", int copies = 1) {
  std::string bin;
  for (float f : {-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 1.0f, 0.0f}) {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    PutU32(bin, u);
  }
  std::string prims;
  for (int i = 0; i < copies; ++i) prims += std::string(i > 0 ? "," : "") + R"({"attributes":{"POSITION":0},"material":0})";
  std::string js =
      R"({"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"scale":[3,3,3]}],"meshes":[{"primitives":[)" + prims + R"(]}],)"
      R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]})" + material_extra +
      R"(}],"accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":)" + std::to_string(count) +
      R"(}],"bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36}]})";
  while (js.size() % 4 != 0) js += ' ';
  std::string out = "glTF";
  PutU32(out, 2);
  PutU32(out, static_cast<uint32_t>(28 + js.size() + bin.size()));
  PutU32(out, static_cast<uint32_t>(js.size()));
  PutU32(out, 0x4E4F534A);
  out += js;
  PutU32(out, static_cast<uint32_t>(bin.size()));
  PutU32(out, 0x004E4942);
  return out + bin;
}

bool LoadGlb(const std::string& s, suzu::render::Mesh& m, std::string& err) {
  return suzu::render::LoadGlbMesh(reinterpret_cast<const uint8_t*>(s.data()), s.size(), m, err);
}

void TestGlbImport() {
  using namespace suzu::render;
  Mesh m;
  std::string err;
  const std::string good = MakeGlb(3);
  CHECK(LoadGlb(good, m, err));
  CHECK(m.positions.size() == 3 && m.parts.size() == 1);
  float r = 0.0f;
  for (const Vec3& v : m.positions) r = std::max(r, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
  CHECK(std::fabs(r - 1.0f) < 1e-4f);

  Scene s;
  s.width = s.height = 60;
  s.ambient = LinearColor{0.5f, 0.5f, 0.5f};
  SceneModel model{};
  model.mesh = std::make_shared<Mesh>(m);
  model.x = model.y = 30;
  model.radius = 25;
  s.models.push_back(model);
  SceneRenderer renderer;
  std::vector<uint8_t> px;
  CHECK(renderer.Render(s, px));
  CHECK(PixelAt(s, px, 30, 35, 3) == 255 && PixelAt(s, px, 30, 35, 2) > 150 && PixelAt(s, px, 30, 35, 1) == 0);
  CHECK(PixelAt(s, px, 12, 14, 3) == 0);  // 三角形尖端朝上，左上角为空

  // 坏文件只报错，不越界
  CHECK(!LoadGlb(MakeGlb(4), m, err) && err.find("out of bounds") != std::string::npos);
  CHECK(!LoadGlb(MakeGlb(3, R"(,"emissiveTexture":{"index":0})"), m, err) && err.find("texture") != std::string::npos);
  for (size_t n = 0; n < good.size(); ++n) CHECK(!LoadGlb(good.substr(0, n), m, err));
}

// 模型转动时只重画它所在的一块，结果必须与整张重算逐字节相同
void TestSceneModelRepaint() {
  using namespace suzu::render;
  auto mesh = std::make_shared<Mesh>();
  std::string err;
  CHECK(LoadGlb(MakeGlb(3), *mesh, err));
  auto glowing = std::make_shared<Mesh>(*mesh);
  for (auto& p : mesh->parts) p.material.emission = LinearColor{};
  for (auto& p : glowing->parts) p.material.emission = LinearColor{1, 1, 1};
  Scene s = MakeScene();
  s.glare = 0.2f;
  s.ambient = LinearColor{0.4f, 0.4f, 0.4f};
  SceneModel model{};
  model.mesh = mesh;
  model.x = 121, model.y = 60, model.radius = 30;  // 压在发光形状的边上
  s.models.push_back(model);
  SceneRenderer r;
  std::vector<uint8_t> px, fresh;
  CHECK(r.Render(s, px) && r.LastFrameRebaked());
  auto same_as_fresh = [&] {
    SceneRenderer other;
    return other.Render(s, fresh) && fresh == px;
  };
  for (int i = 1; i < 8; ++i) {
    s.models[0].rotation.y = i * 0.7f;
    s.models[0].y = 60.0f + static_cast<float>(i % 3) * 2.0f;
    CHECK(r.Render(s, px) && !r.LastFrameRebaked());
    CHECK(same_as_fresh());
  }
  s.models[0].x = 250;  // 移出预留范围：整张重算
  CHECK(r.Render(s, px) && r.LastFrameRebaked() && same_as_fresh());
  s.models[0].mesh = glowing;  // 会照亮周围的模型不能只重画一块
  CHECK(r.Render(s, px) && r.LastFrameRebaked());
  s.models[0].rotation.y = 1.0f;
  CHECK(r.Render(s, px) && r.LastFrameRebaked() && same_as_fresh());
}

// 主题可能来自别人：再极端的光环和模型，一帧也要画得完，画布也不超过平台的上限
void TestSceneLimits() {
  using namespace suzu::render;
  // 叠了很多层的模型读取时就拒绝
  Mesh m;
  std::string err;
  CHECK(LoadGlb(MakeGlb(3, "", 50), m, err));
  CHECK(!LoadGlb(MakeGlb(3, "", 100), m, err) && err.find("overlapping") != std::string::npos);

  // 重复键照样报错，键再多也不慢；值太多直接拒绝
  auto wrap = [](std::string js) {
    while (js.size() % 4 != 0) js += ' ';
    std::string g("glTF", 4);
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) g += static_cast<char>(v >> (8 * i)); };
    u32(2), u32(static_cast<uint32_t>(20 + js.size())), u32(static_cast<uint32_t>(js.size())), u32(0x4E4F534Au);
    return g + js;
  };
  std::string keys;
  for (int i = 0; i < 40; ++i) keys += "\"k" + std::to_string(i) + "\":0,";
  CHECK(!LoadGlb(wrap("{" + keys + "\"z\":0}"), m, err) && err.find("duplicate") == std::string::npos);
  for (const char* dup : {"k3", "k15", "k16", "k39"}) {
    CHECK(!LoadGlb(wrap("{" + keys + "\"" + dup + "\":0}"), m, err) && err.find("duplicate") != std::string::npos);
  }
  std::string zeros = "[0";
  for (int i = 0; i < 200000; ++i) zeros += ",0";
  CHECK(!LoadGlb(wrap("{\"a\":" + zeros + "]}"), m, err) && err.find("too many values") != std::string::npos);

  // 一段弧长过相邻两段的间隔时，多出来的部分被下一段盖住：画出来与刚好相接的一样
  Scene s = MakeScene();
  SceneRing ring{};
  ring.x = 200, ring.y = 80, ring.rx = 150, ring.ry = 60, ring.width = 3;
  ring.color = Rgba{255, 255, 255, 255};
  ring.count = 4, ring.arc = 6.2831853f;
  s.rings.push_back(ring);
  SceneRenderer r;
  std::vector<uint8_t> full, joined;
  CHECK(r.Render(s, full));
  s.rings[0].count = 1;
  CHECK(r.Render(s, joined));
  int off = 0;  // 前后半圈交界处，折线的分点不同会差几个像素
  for (size_t i = 1; i < full.size(); i += 4) off += std::abs(int{full[i]} - int{joined[i]}) > 30;
  CHECK(off < 100);

  // 远超预算的光环：柔光收窄，但线本身还在
  ring.count = 120, ring.glow = 160, ring.width = 8;
  s.rings.assign(8, ring);
  CHECK(r.Render(s, full));
  CHECK(PixelAt(s, full, 200, 140, 1) > 200);

  // 半透明多少都由形状决定谁在最上面，50% 前后不突变
  int last = -1;
  for (float opacity : {0.54f, 0.52f, 0.5f, 0.48f, 0.46f}) {
    Scene p = MakeScene();
    p.elements.pop_back();
    p.elements[0].elevation = 10, p.elements[0].material.opacity = opacity;
    p.ambient = LinearColor{0.8f, 0.8f, 0.8f};
    p.lights.push_back(SceneLight{Vec3{200, 80, 100}, 0, 0, LinearColor{0.5f, 0.5f, 0.5f}});
    CHECK(r.Render(p, full));
    const int v = PixelAt(p, full, 200, 80, 1) * 255 / PixelAt(p, full, 200, 80, 3);
    CHECK(last < 0 || std::abs(v - last) <= 4);
    last = v;
  }

  // 模型也一样：伸出底板外、底板投影落得到的地方，变透明不会突然变暗
  auto flat = std::make_shared<Mesh>();
  CHECK(LoadGlb(MakeGlb(3), *flat, err));
  last = -1;
  for (float opacity : {0.54f, 0.52f, 0.5f, 0.48f, 0.46f}) {
    auto m2 = std::make_shared<Mesh>(*flat);
    for (auto& p : m2->parts) p.material.opacity = opacity;
    Scene p = MakeScene();
    p.elements.pop_back();
    p.elements[0].elevation = 30;
    p.ambient = LinearColor{0.8f, 0.8f, 0.8f};
    p.lights.push_back(SceneLight{Vec3{200, 0, 150}, 0, 0, LinearColor{0.5f, 0.5f, 0.5f}});
    SceneModel model{};
    model.mesh = m2, model.x = 200, model.y = p.elements[0].rect.bottom + 4.0f, model.radius = 30;
    p.models.push_back(model);
    CHECK(r.Render(p, full));
    const int at = static_cast<int>(p.elements[0].rect.bottom) + 6;
    const int v = PixelAt(p, full, 200, at, 2) * 255 / PixelAt(p, full, 200, at, 3);
    CHECK(last < 0 || std::abs(v - last) <= 6);
    last = v;
  }

  CanvasMargins edge{100, 100, 300, 100};
  CHECK(!FitMargins(400, 300, 400000, edge) && edge.right == 300);
  CHECK(FitMargins(400, 300, 200000, edge));
  CHECK((400 + edge.left + edge.right) * (300 + edge.top + edge.bottom) <= 200000);
  CHECK((400 + edge.left + edge.right) * (300 + edge.top + edge.bottom) > 196000);
  CHECK(std::abs(edge.right - edge.left * 3) <= 3);
  edge = {5000, 0, 5000, 0};
  CHECK(FitMargins(400, 10, 1u << 30, edge) && 400 + edge.left + edge.right <= 8192);
}

void TestSceneThemeStrictAndBinding() {
  using namespace suzu::render;
  const std::string head = R"({"version":1,"name":"t","materials":{"a":{"base":"#808080"},"b":{"base":"#000000","emission":{"color":"#00FFFF"}}},)";
  const std::string slots = R"("slots":{"panel":{"material":"a","elevation":5},"selected":{"material":"b"}})";
  const SceneAssetLoader glb = [](const std::string& name, std::vector<uint8_t>& out) {
    const std::string g = MakeGlb(3);
    out.assign(g.begin(), g.end());
    return name == "tri.glb";
  };
  SceneTheme t;
  std::string err;
  auto load = [&](const std::string& js) { return LoadSceneTheme(js, glb, t, err); };
  CHECK(load(head + slots + "}") && !t.Animated());
  CHECK(!load(head + slots + R"(,"glow":1})") && err.find("glow") != std::string::npos);
  CHECK(!load(head + R"("slots":{"panel":{"material":"zzz"}}})") && err.find("zzz") != std::string::npos);
  CHECK(!load(head + slots + R"(,"glare":2})") && err.find("glare") != std::string::npos);
  CHECK(!load(head + slots + R"(,"models":[{"file":"../tri.glb","position":[0,0]}]})"));
  CHECK(!load(head + slots + R"(,"models":[{"file":"none.glb","position":[0,0]}]})"));
  CHECK(!load(head + slots + "} x"));
  CHECK(!load(std::string(200, '[')));
  CHECK(load(head + slots +
             R"(,"lights":[{"anchor":"selected","position":[0.5,0.5,50]}],"models":[{"file":"tri.glb","position":[0.5,0],"offset":[0,-10],"size":40,"spin":[0,90,0]}]})"));
  CHECK(t.Animated());

  // 换选中项：形状、跟随它的灯一起移动，画布外扩由投影和模型范围得出
  CandidateSnapshot snap;
  snap.candidates = {{"1", "aa", ""}, {"2", "bb", ""}};
  Appearance ap;
  ap.shadow_mode = ShadowMode::kNone;
  TextMeasurer measure = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px};
  };
  RenderSession session;
  SceneFrame first, second;
  CHECK(BuildScene(session.Build(snap, ap, 2.0f, measure), t, 2.0f, 0.0, first));
  snap.highlighted = 1;
  CHECK(BuildScene(session.Build(snap, ap, 2.0f, measure), t, 2.0f, 0.0, second));
  CHECK(first.scene.elements.size() == 2 && first.scene.lights.size() == 1 && first.scene.models.size() == 1);
  CHECK(first.origin_y >= 60);  // 半径 40 像素，再上移 10 dp × 2
  if (first.scene.elements.size() == 2 && second.scene.elements.size() == 2) {
    const RectF& r = second.scene.elements[1].rect;
    CHECK(r.left > first.scene.elements[1].rect.left);
    CHECK(std::fabs(second.scene.lights[0].position.x - (r.left + r.right) * 0.5f) < 0.01f);
  }

  // 纯黑的底板也能换颜色；写成 0.05 的下限不会因为浮点误差被拒绝
  {
    SceneTheme black;
    CHECK(LoadSceneTheme(R"({"version":1,"name":"t","materials":{"a":{"base":"#000000"},"b":{"base":"#808080"}},"slots":{"panel":{"material":"a"},"selected":{"material":"b"}},)"
                         R"("halos":[{"size":[0.05,0.05],"color":"#FFFFFF"}]})", glb, black, err));
    SceneAdjust red;
    red.recolor = true;
    red.panel = Rgba{255, 64, 64, 255};
    red.selected = black.selected_color;
    black.Adjust(red);
    CHECK(std::fabs(black.panel.material.base.r - 1.0f) < 1e-3f && black.panel.material.base.g < 0.1f);
  }

  // 画布有上限时裁外扩，候选框还在原来的位置
  SceneFrame tight;
  const size_t room = static_cast<size_t>(first.scene.width) * first.scene.height * 3 / 4;
  snap.highlighted = 0;
  CHECK(BuildScene(session.Build(snap, ap, 2.0f, measure), t, 2.0f, 0.0, tight, room) && tight.clipped && !first.clipped);
  CHECK(static_cast<size_t>(tight.scene.width) * tight.scene.height <= room && tight.scene.elements.size() == 2);
  if (tight.scene.elements.size() == 2) {
    CHECK(std::fabs((tight.scene.elements[0].rect.top - tight.origin_y) - (first.scene.elements[0].rect.top - first.origin_y)) < 0.01f);
  }
  snap.highlighted = 1;

  // 用户调整：颜色没变时材质原样；换色保留发光强度；速度为 0 时不再需要动画
  CHECK(t.selected_color.g == 255 && t.selected_color.r == 0 && t.panel_color.r == 0x80 && t.panel_color.a == 255);
  SceneAdjust adj;
  adj.recolor = true;
  adj.panel = t.panel_color;
  adj.selected = t.selected_color;
  SceneTheme u = t;
  u.Adjust(adj);
  CHECK(u.selected.material.emission.b == t.selected.material.emission.b && u.panel.material.base.r == t.panel.material.base.r);
  CHECK(u.Animated());
  adj.selected = Rgba{255, 0, 0, 128};
  adj.speed = 0.0f, adj.shadow = 2.0f, adj.light = 0.5f;
  u = t;
  u.Adjust(adj);
  CHECK(std::fabs(u.selected.material.emission.r - t.selected.material.emission.g) < 1e-3f && u.selected.material.emission.b == 0.0f);
  CHECK(std::fabs(u.selected.material.opacity - 0.5f) < 0.01f);
  CHECK(!u.Animated() && u.panel.elevation == 10.0f);
  CHECK(std::fabs(u.lights[0].color.r - t.lights[0].color.r * 0.5f) < 1e-5f);
  CHECK(!(adj == SceneAdjust{}) && adj == adj);

  // 颜色跟随用户：总是换成给定的颜色，不透明度与材质自己的相乘
  CHECK(!t.user_colors && !load(head + slots + R"(,"colors":"mine"})") && err.find("colors") != std::string::npos);
  CHECK(load(R"({"version":1,"name":"u","colors":"user","materials":{"p":{"base":"#FCFCFD","opacity":0.5,"metal":0.4}},"slots":{"panel":{"material":"p"}}})"));
  CHECK(t.user_colors && t.panel_color.a == 255 && t.panel.material.metal == 0.4f);
  SceneAdjust mine;
  mine.recolor = true;
  mine.panel = Rgba{30, 31, 36, 128};
  t.Adjust(mine);
  CHECK(std::fabs(t.panel.material.base.b - ToLinear(mine.panel).b) < 1e-5f && std::fabs(t.panel.material.opacity - 0.25f) < 0.01f);

  // 写错的键与取值都指出位置
  const std::pair<const char*, const char*> bad[] = {
      {R"(,"template":"zzz"})", "template"},
      {R"(,"rings":[{"size":[1,1]}]})", "color"},
      {R"(,"rings":[{"size":[1,1],"color":"#FFFFFF","count":500}]})", "count"},
      {R"(,"rings":[{"size":[1,1],"color":"#FFFFFF","trail":1}]})", "trail"},
      {R"(,"halos":[{"color":"#FFFFFF","pulse":{"amount":2,"period":1}}]})", "amount"},
      {R"(,"halos":[{"color":"#FFFFFF","blur":2}]})", "blur"},
  };
  for (const auto& [js, where] : bad) CHECK(!load(head + slots + js) && err.find(where) != std::string::npos);
  CHECK(!load(head + R"("slots":{"item":{"material":"a","lift":3}}})") && err.find("lift") != std::string::npos);
  CHECK(!load(head + R"("slots":{"item":{"material":"a","outline":{"colors":[]}}}})") && err.find("outline") != std::string::npos);

  // 没有面板的主题：选中框上浮，文字跟着走；拼音行有自己的底板；画布大小不随动画变
  CHECK(load(head + R"("template":"card_grid","slots":{"header":{"material":"a"},"item":{"material":"a"},)"
                    R"("selected":{"material":"b","lift":4,"outline":{"colors":["#FFFFFF"],"speed":30}}},)"
                    R"("rings":[{"size":[1.2,1.2],"tilt":-8,"color":"#FFFFFF","speed":60,"arc":30,"trail":true}],)"
                    R"("halos":[{"diameter":80,"color":"#FFFFFF","motion":{"amplitude":[10,5],"period":3,"phase":[0,90]}}],)"
                    R"("models":[{"file":"tri.glb","position":[0.5,0],"size":40,"motion":{"amplitude":[0,30],"period":2}}]})"));
  CHECK(t.Animated() && t.has_layout_template && t.layout_template == RenderTemplateKind::kCardGrid);
  snap.preedit = "ab";
  ap.show_preedit = true;
  RenderPipelineConfig pipe;
  pipe.render_template.kind = t.layout_template;
  const DisplayList& dl = session.Build(snap, ap, 2.0f, measure, &pipe);
  CHECK(BuildScene(dl, t, 2.0f, 0.0, first) && first.scene.elements.size() == 3);
  for (const DrawCommand& c : dl.commands) {
    CHECK(SceneTextLift(t, c, 2.0f) == (c.selected ? 8.0f : 0.0f));
    if (c.kind == DrawOpKind::kFillRoundedRect && c.selected) {
      const RectF& r = first.scene.elements.back().rect;
      CHECK(std::fabs(r.top - (c.rect.top + first.origin_y - 8.0f)) < 0.01f);
    }
  }
  for (int i = 1; i < 12; ++i) {
    CHECK(BuildScene(dl, t, 2.0f, i * 0.37, second));
    CHECK(second.scene.width == first.scene.width && second.scene.height == first.scene.height &&
          second.origin_x == first.origin_x && second.origin_y == first.origin_y);
  }

  // 部件的位置与画出来的一致；隐藏的不画也不列出，其余的序号不变
  CHECK(load(head + slots +
             R"(,"lights":[{"hidden":true,"position":[0,0,50]},{"name":"灯","anchor":"selected","position":[0.5,-1,50]}],)"
             R"("rings":[{"size":[1.2,1.4],"tilt":10,"color":"#FFFFFF","ticks":6}],"halos":[{"diameter":80,"offset":[4,0],"color":"#FFFFFF"}],)"
             R"("models":[{"file":"tri.glb","position":[1,0],"offset":[0,-10],"size":40},{"file":"tri.glb","position":[0,0],"layer":"back"}]})"));
  const DisplayList& flat = session.Build(snap, ap, 2.0f, measure);
  const std::vector<ScenePart> parts = CollectSceneParts(flat, t, 2.0f);
  CHECK(BuildScene(flat, t, 2.0f, 0.0, first) && first.scene.lights.size() == 1);
  CHECK(parts.size() == 5);
  if (parts.size() == 5) {
    const ScenePartKind order[] = {ScenePartKind::kHalo, ScenePartKind::kModel, ScenePartKind::kRing, ScenePartKind::kModel, ScenePartKind::kLight};
    const int index[] = {0, 1, 0, 0, 1};
    for (size_t i = 0; i < 5; ++i) CHECK(parts[i].kind == order[i] && parts[i].index == index[i] && parts[i].behind == (i < 2));
    auto at = [&](const ScenePart& p, float x, float y) {
      return std::fabs(p.x + first.origin_x - x) < 0.01f && std::fabs(p.y + first.origin_y - y) < 0.01f;
    };
    CHECK(at(parts[0], first.scene.halos[0].x, first.scene.halos[0].y) && parts[0].half_w == first.scene.halos[0].rx);
    CHECK(at(parts[2], first.scene.rings[0].x, first.scene.rings[0].y) && parts[2].half_h == first.scene.rings[0].ry && parts[2].stroke == 12.0f);
    CHECK(at(parts[3], first.scene.models[0].x, first.scene.models[0].y) && parts[3].half_w == 40.0f);
    CHECK(at(parts[4], first.scene.lights[0].position.x, first.scene.lights[0].position.y) && parts[4].half_w == 0.0f);
    CHECK(std::fabs(parts[4].y - (parts[4].anchor.top - parts[4].anchor.Height())) < 0.01f);
  }
  CHECK(!load(head + slots + R"(,"lights":[{"hidden":1,"position":[0,0,50]}]})") && err.find("hidden") != std::string::npos);
  CHECK(!load(head + slots + R"(,"models":[{"hidden":true,"file":"none.glb","position":[0,0]}]})"));  // 隐藏的也要检查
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
  int n[10] = {};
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
  CHECK(n[0] == 0 && n[1] == 1 && n[2] == 1 && n[3] == 2 && n[4] == 1 && n[5] == 3 && n[6] == 1);
  CHECK(n[7] == 1 && n[8] == 1 && n[9] == 2);
  CHECK(CollectHitRegions(DisplayList{}).empty());
}

}  // namespace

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
  TestSceneEmitterLightsSurroundings();
  TestSceneCacheAndShadow();
  TestSceneWithoutLights();
  TestSceneOverlays();
  TestGlbImport();
  TestSceneModelRepaint();
  TestSceneLimits();
  TestSceneThemeStrictAndBinding();
  TestHitRegions();
  if (g_failed == 0) {
    std::cout << "suzu_render_tests: ALL PASSED\n";
    return 0;
  }
  std::cerr << "suzu_render_tests: " << g_failed << " failure(s)\n";
  return 1;
}
