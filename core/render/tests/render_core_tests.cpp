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

  // 错误结构体版本/尺寸必须拒绝
  SuzuRenderBuildConfig bad_cfg = cfg;
  bad_cfg.abi_version = 999;
  CHECK(suzu_render_build(s, &bad_cfg, "hello", cands, 2, 0, CMeasure, nullptr, &view) == 0);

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

}  // namespace

int main() {
  TestCommentSplitAndInvalidUtf8();
  TestSkinGeom();
  TestImageOpsLinearPremul();
  TestVerticalPillNoOverflowAndStrokeInset();
  TestBaselineAlignmentAndSkinOpsAndLayers();
  TestClassicCornerRadiusAndLargeLabelBaseline();
  TestCApiHardening();
  if (g_failed == 0) {
    std::cout << "suzu_render_tests: ALL PASSED\n";
    return 0;
  }
  std::cerr << "suzu_render_tests: " << g_failed << " failure(s)\n";
  return 1;
}
