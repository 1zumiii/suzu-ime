// 环境反射、接触阴影、盖在字前面的玻璃、部件随换选转动
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;

int At(const Scene& s, const std::vector<uint8_t>& px, int x, int y, int c = 1) {
  return px[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)];
}
float Linear(int v) { return ToLinear(Rgba{static_cast<uint8_t>(v), 0, 0, 255}).r; }

SceneElement Plate(RectF rect, float grey) {
  SceneElement e{};
  e.rect = rect, e.corner = 6;
  e.material.base = LinearColor{grey, grey, grey};
  return e;
}
SceneEnvironment Daylight() {
  SceneEnvironment e{};
  e.intensity = 1.0f;
  e.sky = e.window = LinearColor{1, 1, 1};
  e.ground = LinearColor{0.2f, 0.2f, 0.2f};
  return e;
}
bool SameAsFresh(const Scene& s, const std::vector<uint8_t>& px) {
  SceneRenderer other;
  std::vector<uint8_t> fresh;
  return other.Render(s, fresh) && fresh == px;
}

void TestReflection() {
  Scene s;
  s.width = 400, s.height = 160;
  s.ambient = LinearColor{0.8f, 0.8f, 0.8f};
  s.elements = {Plate(RectF{20, 20, 380, 140}, 0.3f)};
  SurfaceMaterial& m = s.elements[0].material;
  m.thickness = 6, m.roughness = 0.3f;
  SceneRenderer r;
  std::vector<uint8_t> plain, px;
  CHECK(r.Render(s, plain));
  // 平放的塑料：中间还是作者挑的颜色，只有朝上的边缘亮起来
  s.environment = Daylight();
  CHECK(r.Render(s, px) && r.LastFrameRebaked());
  CHECK(std::abs(At(s, px, 200, 80) - At(s, plain, 200, 80)) <= 2);
  CHECK(At(s, px, 200, 22) > At(s, plain, 200, 22) + 3);
  // 金属：上半映着天，下半映着地
  m.metal = 1.0f;
  CHECK(r.Render(s, px));
  CHECK(At(s, px, 200, 40) > At(s, px, 200, 120) + 30);
  // 只动灯不重算；窗换了方位要重算
  s.lights.push_back(SceneLight{Vec3{100, -60, 90}, 0, 0, LinearColor{0.5f, 0.5f, 0.5f}});
  CHECK(r.Render(s, px) && !r.LastFrameRebaked() && SameAsFresh(s, px));
  s.environment.turn = 1.0f;
  CHECK(r.Render(s, px) && r.LastFrameRebaked() && SameAsFresh(s, px));
  // 不受光的材质也不映东西
  s.lights.clear();
  m.lit = false, m.metal = 0.0f;
  CHECK(r.Render(s, px));
  s.environment = SceneEnvironment{};
  CHECK(r.Render(s, plain) && std::abs(At(s, px, 200, 22) - At(s, plain, 200, 22)) <= 1);
}

void TestContact() {
  // 与闭式解对照：半无限的厚板旁边，挡掉的天光是 ½(1 − d/√(d² + h²))，再按距离收尾
  Scene s;
  s.width = 400, s.height = 400;
  s.ambient = LinearColor{1, 1, 1};
  s.elements = {Plate(RectF{0, 0, 400, 400}, 0.4f), Plate(RectF{0, 0, 200, 400}, 0.4f)};
  s.elements[1].corner = 0, s.elements[1].material.thickness = 20;
  s.contact = 1.0f;
  SceneRenderer r;
  std::vector<uint8_t> px;
  CHECK(r.Render(s, px));
  for (int x : {202, 210, 230}) {
    const float d = static_cast<float>(x) + 0.5f - 200.0f;
    const float want = 0.4f * (1.0f - 0.5f * (1.0f - d / std::sqrt(d * d + 400.0f)) * (1.0f - d / 60.0f));
    CHECK(std::fabs(Linear(At(s, px, x, 200)) - want) < 0.006f);
  }
  CHECK(std::fabs(Linear(At(s, px, 300, 200)) - 0.4f) < 0.004f && std::fabs(Linear(At(s, px, 100, 200)) - 0.4f) < 0.004f);
  // 发光的板不压暗旁边
  s.elements[1].material.emission = LinearColor{1, 1, 1};
  CHECK(r.Render(s, px) && Linear(At(s, px, 204, 200)) > 0.4f);
}

// 选中框滑动时只重算碰得到的一块，必须与整张重算逐字节相同
void TestPartialRebake() {
  std::mt19937 rng(7);
  const auto pick = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };
  for (int round = 0; round < 24; ++round) {
    Scene s;
    s.width = 397, s.height = 171;
    s.ambient = LinearColor{0.5f, 0.55f, 0.6f};
    s.lights.push_back(SceneLight{Vec3{pick(0, 400), -80, 120}, 40, 0, LinearColor{0.6f, 0.5f, 0.4f}});
    s.elements = {Plate(RectF{12, 14, 380, 150}, 0.2f), Plate(RectF{30.5f, 60, 120, 100}, 0.5f), Plate(RectF{150, 60, 240, 100}, 0.5f), Plate(RectF{30, 58, 120, 102}, 0.7f)};
    for (SceneElement& e : s.elements) {
      e.shape = round % 3 == 0 ? ShapeKind::kChamferRect : ShapeKind::kRoundedRect;
      e.elevation = pick(0, 6), e.material.thickness = pick(0, 8), e.material.grain = pick(0, 0.5f), e.material.roughness = pick(0.1f, 1);
      e.material.metal = round % 2 == 0 ? pick(0, 1) : 0.0f;
      e.material.gradient = round % 4 == 1, e.material.base_end = LinearColor{0.1f, 0.3f, 0.6f}, e.material.gradient_angle = 0.6f;
    }
    if (round % 4 == 2) s.elements[0].material.dot_spacing = 9, s.elements[0].material.dot_radius = 1.2f, s.elements[0].material.dot_strength = 0.2f, s.elements[0].material.texture = SurfaceTexture::kHex;
    if (round % 5 == 0) {
      SceneElement ring = Plate(RectF{4, 6, 392, 160}, 0.4f);
      ring.hole = RectF{12, 14, 384, 152}, ring.hole_left = ring.hole_right = 4, ring.material.thickness = 4;
      s.elements.push_back(ring);
    }
    if (round % 2 == 0) s.environment = Daylight();
    if (round % 3 != 1) s.contact = pick(0.2f, 1.0f);
    SceneRenderer r;
    std::vector<uint8_t> px;
    CHECK(r.Render(s, px));
    for (int step = 0; step < 8; ++step) {
      RectF& to = s.elements[3].rect;
      const float x = pick(-20, 330), y = pick(10, 120);
      to = RectF{x, y, x + pick(20, 110), y + pick(10, 50)};
      if (step == 5) s.elements[1].material.base.r = pick(0, 1);
      if (step == 6) s.elements[3].elevation = pick(0, 9);
      CHECK(r.Render(s, px) && r.LastFrameRebaked() && SameAsFresh(s, px));
    }
  }
}

void TestGlass() {
  Scene s;
  s.width = 240, s.height = 100;
  s.ambient = LinearColor{0.6f, 0.6f, 0.6f};
  s.elements = {Plate(RectF{10, 10, 230, 90}, 0.02f), Plate(RectF{40, 26, 200, 74}, 0.02f)};
  s.elements[1].corner = 16;
  s.text_slide.active = true;
  PixelInk ink;
  ink.width = 240, ink.height = 100, ink.stride = 960;
  ink.dry.assign(960 * 100, 0);
  for (int y = 32; y < 34; ++y) for (size_t x = 60 * 4; x < 180 * 4; ++x) ink.dry[static_cast<size_t>(y) * 960 + x] = 255;  // 靠近上沿的一条白线
  ink.wet = ink.dry;
  SceneRenderer r;
  r.SetInk(ink);
  std::vector<uint8_t> plain, px, again;
  CHECK(r.Render(s, plain) && At(s, plain, 120, 32) > 240);
  s.environment = Daylight(), s.environment.intensity = 0.0f;
  s.elements[1].glass.thickness = 24, s.elements[1].glass.shine = 0.0f;
  CHECK(r.Render(s, px) && !r.LastFrameRebaked());
  // 圆管把靠边的字往外推；玻璃外面一点不变，中间也还在原处
  CHECK(At(s, px, 120, 33) < 100 && std::max(At(s, px, 120, 27), At(s, px, 120, 28)) > 150);
  CHECK(At(s, px, 120, 50) == At(s, plain, 120, 50) && At(s, px, 20, 50) == At(s, plain, 20, 50));
  s.elements[1].glass.shine = 1.0f;
  CHECK(r.Render(s, px) && At(s, px, 120, 27) > At(s, plain, 120, 27) + 20);
  CHECK(r.Render(s, again) && again == px);
  s.elements[1].rect = RectF{30, 26, 190, 74};
  CHECK(r.Render(s, px));
  SceneRenderer other;
  other.SetInk(ink);
  CHECK(other.Render(s, again) && again == px);
  // 色散：白线两侧红蓝错开，绿色和中间的平面不变；不折弯时没有色散
  s.elements[1].glass.shine = 0.0f;
  CHECK(r.Render(s, px));
  s.elements[1].glass.dispersion = 1.0f;
  CHECK(r.Render(s, again));
  int apart = 0;
  for (int y = 26; y < 40; ++y) {
    CHECK(At(s, again, 120, y, 1) == At(s, px, 120, y, 1) && At(s, again, 120, y, 3) == At(s, px, 120, y, 3));
    apart = std::max(apart, std::abs(At(s, again, 120, y, 0) - At(s, again, 120, y, 2)));
  }
  CHECK(apart > 40 && At(s, again, 120, 50, 0) == At(s, px, 120, 50, 0));
  s.elements[1].glass.bend = 0.0f;
  CHECK(r.Render(s, again));
  s.elements[1].glass.dispersion = 0.0f;
  CHECK(r.Render(s, px) && again == px);
}

constexpr const char* kSlots = R"("version":1,"name":"t","materials":{"a":{"base":"#808080"}},"slots":{"panel":{"material":"a"},"selected":{"material":"a")";

void TestThemeKeys() {
  SceneTheme t;
  std::string err;
  const auto load = [&](const std::string& tail) { return LoadSceneTheme(std::string("{") + kSlots + tail + "}", nullptr, t, err); };
  CHECK(load("}}") && t.environment.intensity == 0.0f && t.contact == 0.0f && !t.transitions.select.TakesText());
  // 没写的颜色随主题自己的光，只取色相
  CHECK(load(R"(}},"ambient":{"color":"#0000FF","intensity":0.3},"environment":{},"contact":0.5)"));
  CHECK(t.environment.intensity == 1.0f && t.environment.sky.b == 1.0f && t.environment.sky.r == 0.0f && t.contact == 0.5f);
  CHECK(load(R"(}},"environment":{"sky":"#FF0000","intensity":0.5})") && t.environment.sky.r == 1.0f && t.environment.sky.b == 0.0f);
  CHECK(!load(R"(}},"environment":{"cube":"x.hdr"})") && err.find("cube") != std::string::npos);
  CHECK(!load(R"(}},"contact":2)") && err.find("contact") != std::string::npos);
  CHECK(load(R"(,"glass":{"thickness":9}}})") && t.selected.glass.thickness == 9.0f && t.transitions.select.TakesText());
  CHECK(load(R"(,"glass":{"dispersion":0.5}}})") && t.selected.glass.dispersion == 0.5f && !load(R"(,"glass":{"dispersion":2}}})"));
  CHECK(!load(R"(,"glass":{"ior":2}}})") && err.find("ior") != std::string::npos);

  SceneAdjust a{};
  a.shadow = 0.0f;
  CHECK(load(R"(}},"contact":0.5)"));
  t.Adjust(a);
  CHECK(t.contact == 0.0f);
}

void TestPartTurn() {
  auto mesh = std::make_shared<Mesh>();
  mesh->positions = {{-0.7f, -0.7f, 0}, {0.7f, -0.7f, 0}, {0.7f, 0.7f, 0}};
  mesh->indices = {0, 1, 2};
  Mesh::Part part{};
  part.index_count = 3;
  mesh->parts = {part};
  SceneTheme t;
  std::string err;
  CHECK(LoadSceneTheme(std::string("{") + kSlots + "}}}", nullptr, t, err));
  SceneThemeModel m{};
  m.mesh = mesh, m.react = 1.5f;
  t.models.push_back(m);
  t.transitions.select.parts = true;
  CandidateSnapshot snap;
  for (int i = 0; i < 4; ++i) snap.candidates.push_back({"1", "abc", ""});
  Appearance ap;
  const TextMeasurer measure = [](std::string_view s, TextRole, float px, int) { return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px}; };
  SceneMotionState state;
  SceneFrame f;
  double now = 0.0;
  const auto draw = [&](int chosen, bool reduced = false) {
    RenderSession session;
    snap.highlighted = chosen;
    now += 1.0 / 60.0;
    CHECK(BuildSceneWithMotion(session.Build(snap, ap, 1.0f, measure), t, 1.0f, now, state, reduced, f));
    return f.scene.models[0].rotation.y;
  };
  CHECK(draw(0) == 0.0f && !f.settling);
  now += 5.0;  // 停一会儿再换选，照样转
  const float first = draw(1);
  CHECK(first > 0.0f && first < 0.5f && f.settling);
  float last = first;
  for (int i = 0; i < 6; ++i) last = draw(1);
  const float turned = draw(2);  // 转到一半又换：接着转，不跳
  CHECK(turned > last && turned - last < 0.6f);
  int frames = 0;
  for (; f.settling && frames < 90; ++frames) last = draw(2);
  CHECK(frames < 40 && std::fabs(last - 3.0f) < 1e-3f && draw(2) == last && !f.settling);
  CHECK(draw(3, true) == last && !f.settling);  // 减少动态效果：不转
}

}  // namespace

void RunSurroundingsTests() {
  TestReflection();
  TestContact();
  TestPartialRebake();
  TestGlass();
  TestThemeKeys();
  TestPartTurn();
}
