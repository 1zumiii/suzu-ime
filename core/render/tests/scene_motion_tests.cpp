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

// 选中后一直微颤：框、光晕和文字一起动，幅度不超过设定；减弱动态效果或静止时一动不动
void TestTremor() {
  const char* json = R"({"version": 1, "name": "Tremor",
    "materials": {"bg": {"base": "#181C24"}, "sel": {"base": "#101010", "emission": {"color": "#FF8800", "intensity": 1}}},
    "slots": {"panel": {"material": "bg"}, "selected": {"material": "sel"}},
    "halos": [{"anchor": "selected", "color": "#FF8800"}, {"anchor": "panel", "color": "#FF8800"}],
    "transitions": {"select": {"tremor": {"amount": 1, "flicker": 0.4, "rate": 8}}}})";
  SceneTheme theme;
  std::string err;
  CHECK(LoadSceneTheme(json, nullptr, theme, err) && theme.Animated() && theme.transitions.select.TakesText());
  SceneMotionState state;
  SceneFrame rest, f;
  CHECK(BuildSceneWithMotion(MakeList(0), theme, 2.0f, 1.0, state, true, rest) && rest.scene.elements.size() == 2);
  float far = 0.0f, dimmest = 1.0f;
  bool together = true, calm = true;
  for (int i = 0; i < 200; ++i) {
    CHECK(BuildSceneWithMotion(MakeList(0), theme, 2.0f, 2.0 + i / 30.0, state, false, f));
    const auto &e = f.scene.elements[1], &r = rest.scene.elements[1];
    const auto& spot = f.scene.text_slide.spots[0];
    // 只有文字离开原处，底板和光晕不动，跟着明暗
    const float dx = static_cast<float>(spot.dx), dy = static_cast<float>(spot.dy);
    together = together && f.scene.text_slide.active && e.rect.left == r.rect.left && e.rect.top == r.rect.top && spot.rect.left == e.rect.left &&
               f.scene.halos[0].x == rest.scene.halos[0].x && f.scene.halos[0].moving &&
               std::fabs(e.material.emission.r / r.material.emission.r - spot.weight) < 1e-3f;
    calm = calm && !f.settling && f.scene.halos[1].x == rest.scene.halos[1].x && f.scene.elements[0].rect.left == rest.scene.elements[0].rect.left;
    far = std::max({far, std::fabs(dx), std::fabs(dy)});
    dimmest = std::min(dimmest, spot.weight);
  }
  CHECK(together && calm);
  CHECK(far >= 1.0f && far <= 2.0f && dimmest < 0.9f && dimmest >= 0.6f);
  SceneAdjust still;
  still.speed = 0.0f;
  theme.Adjust(still);
  CHECK(!theme.Animated() && BuildSceneWithMotion(MakeList(0), theme, 2.0f, 9.0, state, false, f) && f.scene.text_slide.spots[0].dx == 0 && f.scene.text_slide.spots[0].weight == 1.0f);

  // 原地亮起：灯和光晕跟着新选中的一起亮
  const char* rising = R"({"version": 1, "name": "Rise", "materials": {"bg": {"base": "#181C24"}, "sel": {"base": "#101010"}},
    "slots": {"panel": {"material": "bg"}, "selected": {"material": "sel"}},
    "lights": [{"anchor": "selected", "position": [0.5, 0.5, 20], "color": "#FF8800"}, {"anchor": "panel", "position": [0.5, 0, 60], "color": "#FFFFFF"}],
    "halos": [{"anchor": "selected", "color": "#FF8800"}], "transitions": {"select": {"style": "glow", "rise": 0.4, "fade": 0.4}}})";
  SceneTheme glow_theme;
  SceneMotionState rise_state;
  SceneFrame full;
  CHECK(LoadSceneTheme(rising, nullptr, glow_theme, err) && BuildSceneWithMotion(MakeList(0), glow_theme, 1.0f, 1.0, rise_state, false, full));
  CHECK(BuildSceneWithMotion(MakeList(1), glow_theme, 1.0f, 1.05, rise_state, false, f) && f.scene.lights[0].color.r < full.scene.lights[0].color.r * 0.6f &&
        f.scene.halos[0].opacity < full.scene.halos[0].opacity * 0.6f && f.scene.lights[1].color.r == full.scene.lights[1].color.r);

  // 上下底座：横贯候选框，在候选前面，不改变画布大小，选中框照样找得到
  const char* rails = R"({"version": 1, "name": "Rails", "materials": {"bg": {"base": "#181C24"}, "sel": {"base": "#101010"}},
    "slots": {"panel": {"material": "bg"}, "selected": {"material": "sel"}, "base": {"material": "bg", "height": 5}},
    "transitions": {"select": {"tremor": {"amount": 1}}}})";
  SceneTheme railed;
  SceneMotionState rail_state;
  CHECK(LoadSceneTheme(rails, nullptr, railed, err) && BuildSceneWithMotion(MakeList(1), railed, 2.0f, 1.0, rail_state, true, f));
  CHECK(f.scene.elements.size() == 4 && f.scene.width == 300 && f.scene.height == 48 && f.scene.text_slide.spot_count == 1);
  CHECK(f.scene.elements[2].rect.top == 0.0f && f.scene.elements[2].rect.Height() == 10.0f && f.scene.elements[3].rect.bottom == 48.0f && f.scene.elements[3].rect.Width() == 300.0f);

  // 翻页箭头也有一张卡片：和候选同高，不压着候选
  SceneTheme paged = railed;
  paged.item = paged.pager = paged.selected;
  DisplayList with_pager = MakeList(1);
  with_pager.canvas_w = 340;
  DrawCommand arrow{};
  arrow.kind = DrawOpKind::kDrawText, arrow.layer = RenderLayer::kContent, arrow.text_role = TextRole::kPager;
  with_pager.commands[0].rect.right = 340;
  for (DrawCommand& c : with_pager.commands) if (c.kind == DrawOpKind::kDrawText) c.rect.right = std::min(c.rect.right, 206.0f);
  arrow.rect = RectF{250, 16, 262, 32}, with_pager.commands.push_back(arrow);
  arrow.rect = RectF{280, 16, 292, 32}, with_pager.commands.push_back(arrow);
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.scene.elements.size() == 5);
  const RectF& held = f.scene.elements[2].rect;
  CHECK(held.left > 206.0f && held.left < 250.0f && held.right > 292.0f && held.right <= 332.0f && held.top == 6.0f && held.bottom == 42.0f);
  CHECK(BuildScene(MakeList(1), paged, 1.0f, 0.0, f) && f.scene.elements.size() == 4);
  // 左右封边：上下贯通，右边那块包住箭头、贴着候选，箭头不再另占一张卡片；没有箭头时左右一样宽
  paged.pager.enabled = false, paged.base_sides = {5.0f, 5.0f, 5.0f, 5.0f}, paged.base_pager = true;
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.scene.elements.size() == 6);
  const RectF left_cap = f.scene.elements[4].rect, right_cap = f.scene.elements[5].rect;
  CHECK(left_cap.left == 0.0f && left_cap.top == 0.0f && left_cap.bottom == f.scene.elements[3].rect.bottom);
  CHECK(right_cap.left >= 206.0f && right_cap.left < 250.0f && right_cap.right == 340.0f && right_cap.bottom == left_cap.bottom);
  CHECK(BuildScene(MakeList(1), paged, 1.0f, 0.0, f) && f.scene.elements.size() == 6 && f.scene.elements[5].rect.Width() == f.scene.elements[4].rect.Width());

  // 边框填缝：同一种材质垫在卡片后面，比别的都先画
  paged.base_fill = true;
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.scene.elements.size() == 7 && f.scene.elements[0].material.base.r == paged.base.material.base.r && f.scene.elements[0].rect.Width() >= 300.0f);
  paged.base_fill = false;
  // 切角：边框画成一圈，里面的跟着裁，最多到高度的一半
  paged.base_corner = 40.0f;
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.scene.elements.size() == 3 && !f.scene.elements[2].hole.Empty() && !f.scene.elements[0].clip.Empty());
  CHECK(f.scene.elements[2].corner == f.scene.elements[2].rect.Height() * 0.5f && f.scene.elements[0].clip_corner == f.scene.elements[2].corner);
  paged.base_corner = -1.0f;
  // 描边方式：外部整条长在候选框外，居中一半在里一半在外，都算进不能压住光标的范围
  CHECK(f.solid.Empty());
  paged.base_grow = 1.0f;
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.origin_x >= 5 && f.origin_y >= 5);
  const float ox = static_cast<float>(f.origin_x), oy = static_cast<float>(f.origin_y);
  CHECK(f.scene.elements[2].rect.top == oy - 5.0f && f.scene.elements[2].rect.bottom == oy && f.scene.elements[4].rect.right == ox && f.scene.elements[5].rect.right == ox + 345.0f);
  CHECK(f.scene.elements[5].rect.left < ox + 250.0f && f.solid.top == -5.0f && f.solid.right == 345.0f && f.scene.elements[0].corner == 0.0f);
  paged.base_sides = {6.0f, 6.0f, 6.0f, 6.0f}, paged.base_grow = 0.5f;
  CHECK(BuildScene(with_pager, paged, 1.0f, 0.0, f) && f.scene.elements[2].rect.top == static_cast<float>(f.origin_y) - 3.0f && f.scene.elements[2].rect.Height() == 6.0f);
  const char* lined = R"({"version": 1, "name": "Line", "materials": {"bg": {"base": "#000000"}},
    "slots": {"panel": {"material": "bg", "outline": {"width": 4, "colors": ["#FF0000"], "align": "outside"}}}})";
  SceneTheme ringed;
  CHECK(LoadSceneTheme(lined, nullptr, ringed, err) && BuildScene(MakeList(1), ringed, 1.0f, 0.0, f) && f.origin_x >= 4 && f.origin_y >= 4);
  SceneRenderer pen;
  std::vector<uint8_t> shot;
  pen.Render(f.scene, shot);
  auto red = [&](int y) { return shot[(static_cast<size_t>(y) * f.scene.width + f.scene.width / 2) * 4 + 0] > 150 || shot[(static_cast<size_t>(y) * f.scene.width + f.scene.width / 2) * 4 + 2] > 150; };
  CHECK(red(f.origin_y - 2) && !red(f.origin_y + 2));

  // 有网挡在前面时，即使没有任何动效，文字也交给场景画，选中的字照样是亮的
  const char* mesh = R"({"version": 1, "name": "Mesh",
    "materials": {"bg": {"base": "#181C24"}, "sel": {"base": "#101010", "dots": {"shape": "square", "layer": "front", "spacing": 5, "strength": 0.5}}},
    "slots": {"panel": {"material": "bg"}, "selected": {"material": "sel"}}})";
  SceneTheme veiled;
  SceneMotionState idle;
  CHECK(LoadSceneTheme(mesh, nullptr, veiled, err) && !veiled.Animated() && veiled.transitions.select.TakesText());
  CHECK(BuildSceneWithMotion(MakeList(0), veiled, 2.0f, 1.0, idle, false, f) && !f.settling && f.scene.text_slide.active &&
        f.scene.text_slide.spot_count == 1 && f.scene.text_slide.spots[0].weight == 1.0f);

  // 文字按格子整体挪一个像素，原处不留残影
  PixelInk ink;
  ink.width = ink.height = 5, ink.stride = 20;
  ink.dry.assign(100, 0), ink.wet.assign(100, 0);
  for (int c = 0; c < 4; ++c) ink.wet[(2 * 5 + 2) * 4 + c] = 255;
  SceneTextSlide slide;
  slide.active = true, slide.spot_count = 1;
  slide.spots[0] = SceneTextSpot{RectF{0, 0, 5, 5}, 0.0f, 1.0f, 1, 0};
  std::vector<uint8_t> px(100, 0);
  CompositeSlideText(slide, ink, 5, 5, px);
  CHECK(px[(2 * 5 + 3) * 4] == 255 && px[(2 * 5 + 2) * 4] == 0);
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

// 绘境里改圆角：选中的候选没换，也要马上照新的画
void TestCornerChangesInPlace() {
  for (const char* style : {"slide", "glow", "jump"}) {
    std::string json = kSlideTheme;
    json.replace(json.find("slide"), 5, style);
    SceneTheme theme;
    std::string err;
    CHECK(LoadSceneTheme(json, nullptr, theme, err));
    const auto corner = [&](int selected, float radius, double at, SceneMotionState& state) {
      DisplayList list = MakeList(selected);
      list.commands.back().radius = radius;
      SceneFrame f;
      CHECK(BuildSceneWithMotion(list, theme, 1.0f, at, state, false, f));
      return f.scene.elements.back().corner;
    };
    SceneMotionState state;
    CHECK(corner(0, 13, 1.0, state) == 13);
    CHECK(corner(0, 4, 1.1, state) == 4);
    // 滑到一半时改，停下来也是新的
    corner(1, 4, 1.2, state);
    corner(1, 9, 1.25, state);
    for (int i = 1; i <= 40; ++i) corner(1, 9, 1.25 + i * 0.05, state);
    CHECK(corner(1, 9, 3.5, state) == 9);
  }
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
  TestTremor();
  TestCornerChangesInPlace();
  TestInvalidTransitionsRejected();
  if (g_motion_failed > 0) std::exit(1);
}
