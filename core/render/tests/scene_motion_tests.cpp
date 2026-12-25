#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/pixel_rig.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_theme.h"

namespace {

using namespace suzu::render;

int g_motion_failed = 0;

void Check(bool ok, const char* expr, int line) {
  if (!ok) {
    std::cerr << "FAIL scene_motion_tests.cpp:" << line << ": " << expr << "\n";
    ++g_motion_failed;
  }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

DisplayList MakeList(int selected, const char* first_text = "一") {
  DisplayList d{};
  d.canvas_w = 300;
  d.canvas_h = 48;
  DrawCommand panel{};
  panel.kind = DrawOpKind::kFillRoundedRect;
  panel.layer = RenderLayer::kPanelFill;
  panel.rect = RectF{0, 0, 300, 48};
  panel.radius = 12;
  d.commands.push_back(panel);

  const RectF cells[3] = {
      RectF{8, 6, 88, 42},
      RectF{96, 6, 206, 42},
      RectF{214, 6, 292, 42},
  };
  const char* labels[3] = {first_text, "二三", "四"};
  for (int i = 0; i < 3; ++i) {
    DrawCommand t{};
    t.kind = DrawOpKind::kDrawText;
    t.layer = RenderLayer::kContent;
    t.text_offset = static_cast<uint32_t>(d.text_pool.size());
    d.text_pool += labels[i];
    t.text_length = static_cast<uint32_t>(d.text_pool.size()) - t.text_offset;
    t.rect = cells[i];
    t.selected = (i == selected);
    d.commands.push_back(t);
  }
  if (selected >= 0 && selected < 3) {
    DrawCommand hl{};
    hl.kind = DrawOpKind::kFillRoundedRect;
    hl.layer = RenderLayer::kHighlight;
    hl.rect = cells[selected];
    hl.radius = 8;
    hl.selected = true;
    d.commands.push_back(hl);
  }
  return d;
}

const char* kBaseTheme = R"({
  "version": 1,
  "name": "SlideTest",
  "materials": {
    "bg": { "base": "#181C24", "opacity": 0.95 },
    "sel": { "base": "#3A6EA5", "opacity": 1.0 }
  },
  "slots": {
    "panel": { "material": "bg" },
    "selected": { "material": "sel" }
  }
})";

const char* kSlideTheme = R"({
  "version": 1,
  "name": "SlideTest",
  "materials": {
    "bg": { "base": "#181C24", "opacity": 0.95 },
    "sel": { "base": "#3A6EA5", "opacity": 1.0 }
  },
  "slots": {
    "panel": { "material": "bg" },
    "selected": { "material": "sel" }
  },
  "transitions": {
    "select": { "style": "slide", "duration": 0.2, "feel": "smooth" }
  }
})";

void TestNoTransitionsPixelIdentical() {
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(kBaseTheme, nullptr, theme, err));
  CHECK(!theme.transitions.present);

  const DisplayList list = MakeList(0);
  SceneFrame a, b;
  SceneMotionState state;
  CHECK(BuildScene(list, theme, 2.0f, 0.0, a));
  CHECK(BuildSceneWithMotion(list, theme, 2.0f, 0.0, state, false, b));
  CHECK(!b.settling);

  SceneRenderer r1, r2;
  std::vector<uint8_t> p1, p2;
  CHECK(r1.Render(a.scene, p1));
  CHECK(r2.Render(b.scene, p2));
  CHECK(p1 == p2);
}

void TestSlideInterruptAndSettle() {
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(kSlideTheme, nullptr, theme, err));
  CHECK(theme.transitions.present && theme.transitions.select.style == SceneSelectStyle::kSlide);
  CHECK(!theme.Animated());  // 没有循环动画，到位后不该一直重画

  SceneMotionState state;
  SceneFrame f;
  // 首帧直接到位，不触发重画
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 1.0, state, false, f));
  CHECK(!f.settling);
  CHECK(std::fabs(f.scene.elements[1].rect.left - (8.0f + f.origin_x)) < 0.5f);

  // 切到第 2 个候选，推进半程（0.1s / 0.2s）
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 1.1, state, false, f));
  CHECK(f.settling);
  const float mid_left = f.scene.elements[1].rect.left - f.origin_x;
  const float mid_width = f.scene.elements[1].rect.Width();
  CHECK(mid_left > 8.0f && mid_left < 96.0f);
  CHECK(mid_width > 80.0f && mid_width < 110.0f);  // 宽度跟着目标候选变化

  // 中途打断，立刻切回第 0 个候选：从 mid_left 接着走，不跳回 96
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 1.12, state, false, f));
  CHECK(f.settling);
  const float back_left = f.scene.elements[1].rect.left - f.origin_x;
  CHECK(back_left < mid_left && back_left > 8.0f);

  // 推进到超过 duration，完全到位并停止重画
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 1.35, state, false, f));
  CHECK(!f.settling);
  CHECK(std::fabs((f.scene.elements[1].rect.left - f.origin_x) - 8.0f) < 0.5f);

  // 空闲 1 秒后再换选仍会滑（第一帧 dt 封顶 1/60s，不会一步到位）
  CHECK(BuildSceneWithMotion(MakeList(2), theme, 1.0f, 2.5, state, false, f));
  CHECK(f.settling);
  const float after_idle_left = f.scene.elements[1].rect.left - f.origin_x;
  CHECK(after_idle_left > 8.0f && after_idle_left < 214.0f);

  // 过渡进行中卡住超过 0.6s 才直接到位
  CHECK(BuildSceneWithMotion(MakeList(2), theme, 1.0f, 3.3, state, false, f));
  CHECK(!f.settling);
  CHECK(std::fabs((f.scene.elements[1].rect.left - f.origin_x) - 214.0f) < 0.5f);

  // 高亮加粗导致画布宽度微调时，文字与缩放没变，仍应滑动
  DisplayList bold_list = MakeList(0);
  bold_list.canvas_w = 306;
  CHECK(BuildSceneWithMotion(bold_list, theme, 1.0f, 3.35, state, false, f));
  CHECK(f.settling);
  const float bold_left = f.scene.elements[1].rect.left - f.origin_x;
  CHECK(bold_left > 8.0f && bold_left < 214.0f);

  // 减少动态效果：直接到位
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 3.40, state, true, f));
  CHECK(!f.settling);
  CHECK(std::fabs((f.scene.elements[1].rect.left - f.origin_x) - 8.0f) < 0.5f);

  // 速度为 0：直接到位
  SceneAdjust zero{};
  zero.speed = 0.0f;
  theme.Adjust(zero);
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 3.45, state, false, f));
  CHECK(!f.settling);
  CHECK(std::fabs((f.scene.elements[1].rect.left - f.origin_x) - 96.0f) < 0.5f);
}

void TestTextFollowsHighlightRect() {
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(kSlideTheme, nullptr, theme, err));

  SceneMotionState state;
  SceneFrame f;
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 0.0, state, false, f));
  // 构造两张纯色文字图：dry = 红色，wet = 绿色
  const int w = 300, h = 48;
  PixelInk ink;
  ink.width = w, ink.height = h, ink.stride = w * 4, ink.margin = 0;
  ink.dry.resize(static_cast<size_t>(w) * h * 4, 0);
  ink.wet.resize(static_cast<size_t>(w) * h * 4, 0);
  auto paint = [&](int x, int y) {
    const size_t at = (static_cast<size_t>(y) * w + x) * 4;
    // PBGRA: dry = 红 (0,0,255,255), wet = 绿 (0,255,0,255)
    ink.dry[at + 2] = 255, ink.dry[at + 3] = 255;
    ink.wet[at + 1] = 255, ink.wet[at + 3] = 255;
  };
  paint(40, 24);   // 落在第 0 格内
  paint(250, 24);  // 落在第 2 格内

  SceneRenderer r;
  r.SetInk(std::move(ink));
  std::vector<uint8_t> out;
  CHECK(r.Render(f.scene, out));
  auto at_px = [&](int x, int y) {
    const int ox = x + f.origin_x, oy = y + f.origin_y;
    return &out[(static_cast<size_t>(oy) * f.scene.width + ox) * 4];
  };
  // 框盖住第 0 格 -> 绿色；未盖住第 2 格 -> 红色
  const uint8_t* p0 = at_px(40, 24);
  const uint8_t* p2 = at_px(250, 24);
  CHECK(p0[1] > 200 && p0[2] < 50);
  CHECK(p2[2] > 200 && p2[1] < 50);

  // glow 主题也要正常出字（不丢字）
  const char* kGlowTheme = R"({
    "version": 1, "name": "GlowText",
    "materials": { "bg": { "base": "#181C24", "opacity": 0.95 }, "sel": { "base": "#3A6EA5", "opacity": 1.0 } },
    "slots": { "panel": { "material": "bg" }, "selected": { "material": "sel" } },
    "transitions": { "select": { "style": "glow" } }
  })";
  SceneTheme glow_theme;
  CHECK(LoadSceneTheme(kGlowTheme, nullptr, glow_theme, err));
  SceneMotionState glow_state;
  SceneFrame gf;
  CHECK(BuildSceneWithMotion(MakeList(0), glow_theme, 1.0f, 0.0, glow_state, false, gf));
  std::vector<uint8_t> gout;
  CHECK(r.Render(gf.scene, gout));
  const uint8_t* gp0 = &gout[(static_cast<size_t>(24 + gf.origin_y) * gf.scene.width + (40 + gf.origin_x)) * 4];
  const uint8_t* gp2 = &gout[(static_cast<size_t>(24 + gf.origin_y) * gf.scene.width + (250 + gf.origin_x)) * 4];
  CHECK(gp0[1] > 200 && gp0[2] < 50);
  CHECK(gp2[2] > 200 && gp2[1] < 50);
}

void TestGlowTrailAndResume() {
  const char* kGlow = R"({
    "version": 1, "name": "GlowTrail",
    "materials": { "bg": { "base": "#181C24", "opacity": 0.95 }, "sel": { "base": "#F59E0B", "opacity": 1.0 } },
    "slots": { "panel": { "material": "bg" }, "selected": { "material": "sel" } },
    "transitions": { "select": { "style": "glow", "rise": 0.05, "fade": 0.40 } }
  })";
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(kGlow, nullptr, theme, err));
  CHECK(!theme.Animated());

  SceneMotionState state;
  SceneFrame f;
  // 首帧直接到位，只有底板 + 选中框（2 个元素）
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 1.0, state, false, f));
  CHECK(!f.settling && f.scene.elements.size() == 2);

  // 空闲 1 秒后切到第 1 格：旧格进入残辉（共 3 个元素），新格按 rise 亮起
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 2.0, state, false, f));
  CHECK(f.settling && f.scene.elements.size() == 3);
  const float trail_op = f.scene.elements[1].material.opacity;
  const float cur_op = f.scene.elements[2].material.opacity;
  CHECK(trail_op > 0.8f && trail_op < 1.0f);
  CHECK(cur_op > 0.1f && cur_op < 0.6f);

  // 推进 0.05s：新格已满亮，旧格仍在残辉，文字也带两个加权区域
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 2.05, state, false, f));
  CHECK(f.settling && f.scene.elements.size() == 3);
  CHECK(f.scene.elements[2].material.opacity > 0.99f);
  CHECK(f.scene.elements[1].material.opacity < trail_op);
  CHECK(f.scene.text_slide.spot_count == 2);

  // 中途切回第 0 格：从残辉接着亮，不归零
  const float before_resume = f.scene.elements[1].material.opacity;
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 2.07, state, false, f));
  CHECK(f.settling && f.scene.elements.size() == 3);
  CHECK(f.scene.elements[2].material.opacity > before_resume);

  // 推进超过 fade（0.5s 后）：残辉完全熄灭，只剩 2 个元素且停止重画
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 2.57, state, false, f));
  CHECK(!f.settling && f.scene.elements.size() == 2);
}

// 每格都有底框的主题：换选途中选中那格垫着底框，选中框和残辉画在所有底框之上，往左换也一样
void TestCardsUnderTransition() {
  const auto cards = [](int selected) {
    DisplayList d = MakeList(selected);
    std::vector<DrawCommand> out;
    for (const DrawCommand& c : d.commands) {
      if (c.kind != DrawOpKind::kFillRoundedRect || c.layer != RenderLayer::kHighlight) { out.push_back(c); continue; }
      for (int i = 0; i < 3; ++i) {
        DrawCommand k = c;
        k.rect = MakeList(i).commands.back().rect;
        k.selected = i == selected;
        out.push_back(k);
      }
    }
    d.commands = std::move(out);
    return d;
  };
  for (const char* style : {"slide", "glow"}) {
    const std::string json = std::string(R"({"version": 1, "name": "Cards",
      "materials": {"bg": {"base": "#181C24"}, "card": {"base": "#303030"}, "sel": {"base": "#F59E0B"}},
      "slots": {"panel": {"material": "bg"}, "item": {"material": "card", "outline": {"width": 2, "colors": ["#FFFFFF"]}}, "selected": {"material": "sel"}},
      "transitions": {"select": {"style": ")") + style + R"(", "duration": 0.4, "rise": 0.2, "fade": 0.4}}})";
    SceneTheme theme;
    std::string err;
    CHECK(LoadSceneTheme(json, nullptr, theme, err));
    SceneMotionState state;
    SceneFrame f;
    CHECK(BuildSceneWithMotion(cards(2), theme, 1.0f, 1.0, state, false, f));
    CHECK(f.scene.elements.size() == 4);
    CHECK(BuildSceneWithMotion(cards(0), theme, 1.0f, 1.05, state, false, f));
    const bool glow = std::string(style) == "glow";
    const auto& e = f.scene.elements;
    CHECK(f.settling && e.size() == (glow ? 6u : 5u));
    for (size_t i = 1; i < 4 && i < e.size(); ++i) CHECK(e[i].outline.width > 0.0f);  // 三格底框都在
    for (size_t i = 4; i < e.size(); ++i) CHECK(e[i].outline.width <= 0.0f);          // 选中框与残辉在后
    if (glow) CHECK(e[4].presence > 0.5f && e[4].presence < 1.0f && e[5].presence < 1.0f);
    CHECK(BuildSceneWithMotion(cards(0), theme, 1.0f, 1.3, state, false, f));
    CHECK(BuildSceneWithMotion(cards(0), theme, 1.0f, 1.55, state, false, f));
    CHECK(!f.settling && f.scene.elements.size() == 4);
  }
}

void TestPulseEffectsAndSettle() {
  const char* kPulse = R"({
    "version": 1, "name": "PulseTest",
    "materials": { "bg": { "base": "#181C24", "opacity": 0.95 }, "sel": { "base": "#3A6EA5", "opacity": 1.0 } },
    "slots": {
      "panel": { "material": "bg" },
      "selected": { "material": "sel", "outline": { "width": 1.5, "colors": ["#88CCFF"] } }
    },
    "transitions": {
      "select": {
        "style": "slide", "duration": 0.18,
        "pulse": { "duration": 0.24, "outline_bloom": 1.2, "glow": 1.5, "scale": 0.08 }
      }
    }
  })";
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(kPulse, nullptr, theme, err));

  SceneMotionState state;
  SceneFrame f0, f1, f2;
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 1.0f, 1.0, state, false, f0));
  CHECK(!f0.settling);
  const float base_bloom = f0.scene.elements[1].outline.bloom;
  const float base_em = f0.scene.elements[1].material.emission.b;

  // 切到第 1 格并推进到峰值附近（~0.06s）
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 1.02, state, false, f1));
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 1.06, state, false, f1));
  CHECK(f1.settling);
  CHECK(f1.scene.elements[1].outline.bloom > base_bloom + 0.8f);
  CHECK(f1.scene.elements[1].material.emission.b > base_em + 0.8f);
  CHECK(f1.scene.elements[1].rect.Height() > 36.0f + 1.0f);  // 轻弹放大

  // 推进到超过 duration（0.3s 后）：全部回落到位并停止重画
  CHECK(BuildSceneWithMotion(MakeList(1), theme, 1.0f, 1.35, state, false, f2));
  CHECK(!f2.settling);
  CHECK(std::fabs(f2.scene.elements[1].outline.bloom - base_bloom) < 0.01f);
  CHECK(std::fabs(f2.scene.elements[1].rect.Height() - 36.0f) < 0.5f);
}

void TestInvalidTransitionsRejected() {
  SceneTheme theme;
  std::string err;
  CHECK(!LoadSceneTheme(R"({"version":1,"name":"X","materials":{},"slots":{},"transitions":{"select":{"style":"warp"}}})", nullptr, theme, err));
  CHECK(!LoadSceneTheme(R"({"version":1,"name":"X","materials":{},"slots":{},"transitions":{"select":{"duration":9}}})", nullptr, theme, err));
  CHECK(!LoadSceneTheme(R"({"version":1,"name":"X","materials":{},"slots":{},"transitions":{"select":{"pulse":{"scale":0.8}}}})", nullptr, theme, err));
  CHECK(!LoadSceneTheme(R"({"version":1,"name":"X","materials":{},"slots":{},"transitions":{"select":{"pulse":{"bad":1}}}})", nullptr, theme, err));
  CHECK(!LoadSceneTheme(R"({"version":1,"name":"X","materials":{},"slots":{},"transitions":{"unknown":{}}})", nullptr, theme, err));
}

}  // namespace

void RunSceneMotionTests() {
  g_motion_failed = 0;
  TestNoTransitionsPixelIdentical();
  TestSlideInterruptAndSettle();
  TestTextFollowsHighlightRect();
  TestGlowTrailAndResume();
  TestCardsUnderTransition();
  TestPulseEffectsAndSettle();
  TestInvalidTransitionsRejected();
  if (g_motion_failed > 0) std::exit(1);
}
