// 模型、流星自带的灯和软影
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;

std::shared_ptr<const Mesh> Quad() {
  auto m = std::make_shared<Mesh>();
  m->positions = {{-0.7f, -0.7f, 0}, {0.7f, -0.7f, 0}, {0.7f, 0.7f, 0}, {-0.7f, 0.7f, 0}};
  m->indices = {0, 1, 2, 0, 2, 3};
  Mesh::Part p{};
  p.index_count = 6;
  p.material.base = LinearColor{0.2f, 0.2f, 0.2f};
  m->parts = {p};
  return m;
}

void TestGlowAndShadow() {
  Scene s;
  s.width = 400;
  s.height = 120;
  s.ambient = LinearColor{0.5f, 0.5f, 0.5f};
  SceneElement panel{};
  panel.rect = RectF{10, 10, 390, 110};
  panel.material.base = LinearColor{0.2f, 0.2f, 0.2f};
  s.elements.push_back(panel);
  SceneModel m{};
  m.mesh = Quad();
  m.x = 100, m.y = 60, m.radius = 20;
  s.models.push_back(m);
  SceneRenderer r;
  std::vector<uint8_t> plain, px;
  auto at = [](const std::vector<uint8_t>& v, int x, int y) { return static_cast<int>(v[(static_cast<size_t>(y) * 400 + x) * 4 + 1]); };
  CHECK(r.Render(s, plain));

  // 只照亮附近的形状：模型自己、照射半径以外和形状以外都不变
  s.glows.push_back(SceneGlow{Vec3{100, 60, 20}, LinearColor{2, 2, 2}, 90});
  CHECK(r.Render(s, px) && !r.LastFrameRebaked());
  CHECK(at(px, 125, 60) > at(plain, 125, 60) + 15);
  CHECK(at(px, 125, 60) > at(px, 150, 60) && at(px, 150, 60) > at(plain, 150, 60));
  CHECK(at(px, 100, 60) == at(plain, 100, 60) && at(px, 200, 60) == at(plain, 200, 60) && at(px, 100, 4) == at(plain, 100, 4));

  // 会反光的表面映出灯来；拖尾整条都亮，越往后越暗
  s.elements[0].material.reflect = 0.5f;
  std::vector<uint8_t> shiny;
  CHECK(r.Render(s, shiny));
  CHECK(at(shiny, 125, 60) > at(px, 125, 60) + 10 && at(shiny, 300, 60) == at(plain, 300, 60));
  s.elements[0].material.reflect = 0;
  s.glows[0].tail_count = 1;
  s.glows[0].tail[0] = SceneGlow::Point{300, 60, 0.3f};
  CHECK(r.Render(s, px));
  CHECK(at(px, 180, 60) > at(px, 290, 60) && at(px, 290, 60) > at(plain, 290, 60) && at(px, 180, 60) > at(plain, 180, 60) + 10);

  // 没有灯时影子落在正下方，跟着模型走；不影响模型
  s.glows.clear();
  s.models[0].shadow = 0.8f;
  s.models[0].lift = 12;
  CHECK(r.Render(s, px));
  CHECK(at(px, 100, 77) < at(plain, 100, 77) - 10 && at(px, 100, 60) == at(plain, 100, 60) && at(px, 300, 60) == at(plain, 300, 60));
  s.models[0].x = 300;
  CHECK(r.Render(s, px));
  CHECK(at(px, 100, 77) == at(plain, 100, 77) && at(px, 300, 77) < at(plain, 100, 77) - 10);

  // 宝石：迎光的切面比背光的亮得多，普通模型在没有灯时两面一样
  auto facet = [&](float gem, float tilt) {
    Scene one = s;
    one.models[0].gem = gem, one.models[0].shadow = 0;
    one.models[0].rotation = Vec3{0, tilt, 0};
    CHECK(r.Render(one, px));
    return at(px, 300, 60);
  };
  CHECK(facet(0, 0.7f) == facet(0, -0.7f));
  const int one_side = facet(1, 0.7f), other = facet(1, -0.7f);
  CHECK(std::max(one_side, other) > std::min(one_side, other) * 3 / 2);

  // 泛光只加颜色，不改透明度；不写时一个像素都不变
  {
    Scene one = s;
    one.glows.clear();
    std::vector<uint8_t> without, with;
    CHECK(r.Render(one, without));
    one.models[0].bloom = 3;
    CHECK(r.Render(one, with));
    int brighter = 0;
    bool same_alpha = true, darker = false;
    for (size_t i = 0; i < with.size(); i += 4) {
      same_alpha = same_alpha && with[i + 3] == without[i + 3];
      brighter += with[i + 2] > without[i + 2];
      darker = darker || with[i + 2] < without[i + 2];
    }
    CHECK(same_alpha && !darker && brighter > 200);
    one.models[0].bloom = 0;
    CHECK(r.Render(one, with) && with == without);

    // 流星靠近时照亮模型，只有 around 大于 0 的才算
    SceneGlow g{};
    g.position = Vec3{one.models[0].x - 30, one.models[0].y, 12};
    g.color = LinearColor{2, 2, 2}, g.reach = 54, g.k = 0;
    one.glows = {g};
    CHECK(r.Render(one, with));
    const int plain = at(with, static_cast<int>(one.models[0].x), static_cast<int>(one.models[0].y));
    one.glows[0].around = 1;
    CHECK(r.Render(one, with));
    CHECK(at(with, static_cast<int>(one.models[0].x), static_cast<int>(one.models[0].y)) > plain);
  }

  // 光环只有前半圈投影
  s.models.clear();
  CHECK(r.Render(s, plain));
  SceneRing ring{};
  ring.x = 200, ring.y = 50, ring.rx = 150, ring.ry = 25;
  ring.width = 6;
  ring.shadow = 1, ring.lift = 10;
  ring.color = Rgba{0, 0, 0, 0};
  s.rings.push_back(ring);
  CHECK(r.Render(s, px));
  CHECK(at(px, 200, 78) < at(plain, 200, 78) - 5 && at(px, 200, 28) == at(plain, 200, 28));
}

void TestGlowTheme() {
  const std::string head = R"({"version": 1, "name": "t", "materials": {"m": {"base": "#202020"}}, "slots": {"item": {"material": "m"}, "selected": {"material": "m"}},
    "ambient": {"intensity": 0.5}, "rings": [{"size": [1, 1], "color": "#FFFFFF", "trail": true, "arc": 30, "start": )";
  const auto load = [&](const std::string& tail, SceneTheme& t) {
    std::string why;
    return LoadSceneTheme(head + tail + "}]}", nullptr, t, why);
  };
  DisplayList list{};
  list.canvas_w = 200, list.canvas_h = 60;
  DrawCommand panel{};
  panel.kind = DrawOpKind::kFillRoundedRect;
  panel.layer = RenderLayer::kPanelFill;
  panel.rect = RectF{0, 0, 200, 60};
  list.commands.push_back(panel);
  const std::string light = R"(, "light": {"color": "#FF0000", "intensity": 3, "height": 10})";
  SceneTheme front, back;
  CHECK(load("90" + light, front) && load("-90" + light, back));
  SceneFrame f;
  CHECK(BuildScene(list, front, 2.0f, 0, f) && f.scene.glows.size() == 1);   // 在前面时亮，位置就是流星的头
  const SceneGlow g = f.scene.glows[0];
  CHECK(g.position.z == 20 && g.color.r > 2.9f && g.color.g == 0 && g.position.y > f.scene.rings[0].y + 20);
  CHECK(g.tail_count == 6 && g.tail[0].k < 1 && g.tail[5].k == 0 && g.tail[2].x != g.position.x);
  CHECK(BuildScene(list, back, 2.0f, 0, f) && f.scene.glows.empty());       // 绕到后面就不照正面
  SceneAdjust dim{};
  dim.light = 0;
  front.Adjust(dim);
  CHECK(BuildScene(list, front, 2.0f, 0, f) && f.scene.glows.empty());
  CHECK(!load(R"(0, "light": {"color": "#FF0000", "power": 3})", front) && !load(R"(0, "shadow": 2)", front));
}

// 只有平台垫好模糊背景（ShowBackdrop）时底板才变透，并且不把自己的投影透出来
void TestFrost() {
  const std::string head = R"({"version": 1, "name": "t", "materials": {"m": {"base": "#202020"}}, "ambient": {"intensity": 0.5},
    "slots": {"panel": {"material": "m", "elevation": 8}, "selected": {"material": "m"}}, "frost": )";
  std::string why;
  SceneTheme t, bad;
  CHECK(LoadSceneTheme(head + "0.4}", nullptr, t, why) && !LoadSceneTheme(head + "0.95}", nullptr, bad, why));
  DisplayList list{};
  list.canvas_w = 200, list.canvas_h = 60;
  DrawCommand panel{};
  panel.kind = DrawOpKind::kFillRoundedRect;
  panel.layer = RenderLayer::kPanelFill;
  panel.rect = RectF{0, 0, 200, 60};
  list.commands.push_back(panel);
  SceneFrame f;
  CHECK(BuildScene(list, t, 2.0f, 0, f) && f.panel == 0);
  SceneRenderer r;
  std::vector<uint8_t> px;
  const auto alpha = [&](int x, int y) {
    return static_cast<int>(px[(static_cast<size_t>(f.origin_y + y) * static_cast<size_t>(f.scene.width) + static_cast<size_t>(f.origin_x + x)) * 4 + 3]);
  };
  CHECK(r.Render(f.scene, px) && alpha(100, 30) == 255);
  const int below = alpha(100, 66);
  ShowBackdrop(t, f);
  CHECK(r.Render(f.scene, px) && std::abs(alpha(100, 30) - 153) <= 1);
  CHECK(alpha(100, 66) > 0 && alpha(100, 66) <= below);   // 外圈的投影还在，随底板变淡
  t.frost = 0;
  CHECK(BuildScene(list, t, 2.0f, 0, f));
  ShowBackdrop(t, f);
  CHECK(r.Render(f.scene, px) && alpha(100, 30) == 255);
}

}  // namespace

void RunSceneGlowTests() {
  TestFrost();
  TestGlowAndShadow();
  TestGlowTheme();
}
