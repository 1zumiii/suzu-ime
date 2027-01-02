// 光线追踪的阴影：方向跟着灯转、灯大边缘软、后面的模型挡不住候选框，以及接着算的结果和从头算的一样
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../src/appearance/json_edit.h"
#include "../src/appearance/scene_editor.h"
#include "suzu/render/scene.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
using Pixels = std::vector<uint8_t>;

// 一根竖着的方柱，四面朝外
std::shared_ptr<Mesh> Post(float w, float h, float d) {
  auto m = std::make_shared<Mesh>();
  for (int axis = 0; axis < 3; ++axis) {
    for (const float side : {-1.0f, 1.0f}) {
      const auto at = [&](float a, float b) {
        const float v[3] = {side, a, b};
        Vec3 p{};
        (axis == 0 ? p.x : axis == 1 ? p.y : p.z) = v[0], (axis == 0 ? p.y : axis == 1 ? p.z : p.x) = v[1], (axis == 0 ? p.z : axis == 1 ? p.x : p.y) = v[2];
        return Vec3{p.x * w, p.y * h, p.z * d};
      };
      const uint32_t n = static_cast<uint32_t>(m->positions.size());
      for (const auto& c : {std::pair{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}) m->positions.push_back(at(c.first, c.second * side));
      for (int i = 0; i < 4; ++i) m->normals.push_back(Vec3{axis == 0 ? side : 0, axis == 1 ? side : 0, axis == 2 ? side : 0});
      for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m->indices.push_back(n + i);
    }
  }
  Mesh::Part part{};
  part.index_count = static_cast<uint32_t>(m->indices.size());
  part.material.base = LinearColor{0.2f, 0.2f, 0.2f};
  m->parts.push_back(part);
  return m;
}

// 一整块板，正中立着一根柱子
Scene Stage(float light_x, float light_size = 0.0f, float z = 10.0f) {
  Scene s;
  s.width = 240, s.height = 160, s.ambient = LinearColor{0.05f, 0.05f, 0.05f};
  SceneElement e{};
  e.rect = RectF{10, 10, 230, 150};
  e.material.base = LinearColor{0.5f, 0.5f, 0.5f};
  e.material.opacity = z < 0.0f ? 0.5f : 1.0f, e.material.roughness = 1.0f;
  s.elements.push_back(e);
  SceneModel m{};
  m.mesh = Post(0.15f, 1.0f, 0.3f), m.x = 120, m.y = 80, m.radius = 40, m.z = z;
  s.models.push_back(m);
  SceneLight l{};
  l.position = Vec3{light_x, 80, 60}, l.half_w = light_size, l.half_h = light_size, l.color = LinearColor{1, 1, 1}, l.shadow = 1.0f;
  s.lights.push_back(l);
  return s;
}
Pixels Draw(const Scene& s) {
  SceneRenderer r;
  Pixels px, again;
  CHECK(r.Render(s, px) && r.Render(s, again) && px == again);
  return px;
}
int At(const Scene& s, const Pixels& px, int x, int y) { return px[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4 + 1]; }
// 一行里影子让每个像素暗了百分之几
std::vector<int> Dark(Scene s, int y = 80) {
  const Pixels with = Draw(s);
  for (SceneLight& l : s.lights) l.shadow = 0.0f;
  for (SceneModel& m : s.models) m.shadow = 0.0f;
  const Pixels without = Draw(s);
  std::vector<int> out;
  for (int x = 0; x < s.width; ++x) out.push_back((At(s, without, x, y) - At(s, with, x, y)) * 100 / std::max(1, At(s, without, x, y)));
  return out;
}
int Most(const std::vector<int>& d, int from, int to) { return *std::max_element(d.begin() + from, d.begin() + to); }

// 影子落在背着灯的一边，灯换到对面就跟着翻过去
void TestTurns() {
  const std::vector<int> left = Dark(Stage(40)), right = Dark(Stage(200));
  CHECK(Most(left, 130, 170) > 40 && Most(left, 20, 110) <= 2);
  CHECK(Most(right, 70, 110) > 40 && Most(right, 130, 220) <= 2);
  Scene half = Stage(40);
  half.lights[0].shadow = 0.5f;
  const int some = Most(Dark(half), 130, 170);
  CHECK(some > 10 && some < Most(left, 130, 170));
}

// 灯越大，影子边缘过渡得越宽
void TestSoftens() {
  const auto edge = [](const std::vector<int>& d) {
    return std::count_if(d.begin() + 130, d.begin() + 225, [](int v) { return v > 4 && v < 31; });
  };
  CHECK(edge(Dark(Stage(40, 30))) > edge(Dark(Stage(40))) * 2);
}

// 候选框后面的模型照不到候选框上，前面的才会
void TestBehind() {
  Scene s = Stage(40, 0.0f, -14.0f);
  s.elements[0].material.opacity = 1.0f;
  const std::vector<int> d = Dark(s);
  CHECK(Most(d, 12, 228) <= 1);
}

// 灯、模型、形状各自动起来，接着算的每一帧都和从头算的一样
void TestKeeps() {
  Scene s = Stage(40, 8);
  SceneLight second = s.lights[0];
  second.position.x = 190, second.color = LinearColor{0.6f, 0.3f, 0.1f};
  s.lights.push_back(second);
  SceneModel back = s.models[0];
  back.z = -12, back.x = 60, back.y = 20;
  s.models.push_back(back);
  SceneRenderer warm;
  Pixels px;
  for (int step = 0; step < 14; ++step) {
    if (step >= 2 && step < 5) s.lights[1].position.x -= 9.0f;
    if (step >= 5 && step < 8) s.models[0].rotation.y += 0.3f;
    if (step >= 8 && step < 10) s.elements[0].rect.right -= 6.0f;
    if (step == 10) s.lights[0].color = LinearColor{};
    if (step == 11) s.lights[0].color = LinearColor{1, 1, 1};
    if (step == 12) s.lights[1].shadow = 0.0f;
    if (step == 13) s.models.pop_back();
    CHECK(warm.Render(s, px) && px == Draw(s));
  }
}

void TestKeys() {
  using namespace suzu::appearance;
  const auto theme = [](const std::string& light) { return R"({"version":1,"name":"t","materials":{"p":{"base":"#112233"}},"slots":{"item":{"material":"p"},"selected":{"material":"p"}},"text":{"text":"#ffffff","selected":"#ffffff","label":"#ffffff"},"lights":[)" + light + "]}"; };
  SceneTheme out;
  std::string error;
  CHECK(LoadSceneTheme(theme(R"({"position":[0.5,0,40],"shadow":0.8})"), nullptr, out, error) && std::fabs(out.lights[0].shadow - 0.8f) < 1e-6f);
  CHECK(!LoadSceneTheme(theme(R"({"position":[0.5,0,40],"shadow":1.5})"), nullptr, out, error) && error.find("shadow") != std::string::npos);
  const auto view = [&](const std::string& light) { return *SceneEdit(Object({{"scene", String(theme(light))}, {"ops", Array()}})).Find("view"); };
  const Value with = view(R"({"position":[0.5,0,40],"shadow":0.8})"), without = view(R"({"position":[0.5,0,40]})");
  CHECK(with.Find("needs")->string == "4.2.0" && with.Find("traced")->boolean);
  CHECK(without.Find("needs")->string.empty() && !without.Find("traced")->boolean);
}
}  // namespace

void RunRayShadowTests() {
  TestTurns();
  TestSoftens();
  TestBehind();
  TestKeeps();
  TestKeys();
}
