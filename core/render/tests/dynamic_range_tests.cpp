// 高动态范围：底板与文字不变、亮部保色相、扩展范围只在该用时用、坏数据
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
using Pixels = std::vector<uint8_t>;

size_t At(const Scene& s, int x, int y) { return (static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4; }
int Most(const Pixels& a, const Pixels& b) {
  int most = a.size() == b.size() ? 0 : 999;
  for (size_t i = 0; i < a.size() && most < 999; ++i) most = std::max(most, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
  return most;
}
float Apart(const Pixels& a, const Pixels& b) {  // 平均差多少
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i) sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
  return static_cast<float>(sum / static_cast<double>(std::max<size_t>(1, a.size())));
}
float FromHalf(uint16_t h) {
  const int e = (h >> 10) & 31;
  return e == 0 ? static_cast<float>(h & 1023) * std::ldexp(1.0f, -24) : std::ldexp(1.0f + static_cast<float>(h & 1023) / 1024.0f, e - 15);
}

Scene Board() {
  Scene s;
  s.width = 240, s.height = 120;
  s.ambient = LinearColor{1, 1, 1};
  SceneElement e{};
  e.rect = RectF{20, 20, 220, 100}, e.corner = 8;
  e.material.base = ToLinear(Rgba{40, 52, 96, 255});
  s.elements = {e};
  return s;
}
Scene Glowing(float bloom = 4.0f) {
  Scene s = Board();
  SceneRing r{};
  r.x = 120, r.y = 60, r.rx = 60, r.ry = 30, r.width = 4, r.color = Rgba{255, 196, 90, 255}, r.bloom = bloom, r.z = 20;
  s.rings = {r};
  return s;
}

// 底板、投影、半透明和文字与原来的画法一致，只差抖动和几层叠起来的取整
void TestPlain() {
  Scene s = Board();
  s.elements[0].elevation = 6;
  s.elements[0].material.opacity = 0.7f;
  s.elements.push_back(s.elements[0]);
  s.elements[1].rect = RectF{40, 30, 100, 90}, s.elements[1].material.base = LinearColor{0.95f, 0.9f, 0.8f}, s.elements[1].material.opacity = 1.0f;
  s.elements[1].shadow.on = true, s.elements[1].shadow.blur = 6, s.elements[1].shadow.opacity = 0.6f;
  s.elements[0].fx.line_strength = 0.4f, s.elements[0].fx.line_spacing = 4, s.elements[0].fx.noise = 0.1f;
  PixelInk ink;
  ink.width = 240, ink.height = 120, ink.stride = 960;
  ink.dry.assign(960 * 120, 0);
  for (size_t i = 0; i < ink.dry.size(); i += 4) {
    const size_t x = i / 4 % 240, y = i / 960;
    if (x < 50 || x > 190 || y < 40 || y > 80) continue;
    const int k = static_cast<int>((x * 7 + y * 13) % 256);
    ink.dry[i] = ink.dry[i + 1] = static_cast<uint8_t>(k * 220 / 255), ink.dry[i + 2] = static_cast<uint8_t>(k), ink.dry[i + 3] = static_cast<uint8_t>(k);
  }
  ink.wet = ink.dry;
  s.text_slide.active = true;
  SceneRenderer a, b;
  a.SetInk(ink), b.SetInk(ink);
  Pixels was, now;
  CHECK(a.Render(s, was));
  s.linear = true, s.hdr = 0.5f;
  CHECK(b.Render(s, now) && Most(was, now) <= 5 && Apart(was, now) < 0.6f && b.Extended().empty() && b.Peak() <= 1.02f);
}

void TestHighlight() {
  Scene s = Glowing();
  SceneRenderer r, other;
  Pixels old, px, again;
  CHECK(r.Render(s, old) && r.Peak() == 0.0f);
  s.linear = true, s.hdr = 1.0f;
  CHECK(r.Render(s, px) && r.Peak() > 1.1f && r.Extended().empty() && px.size() == old.size());
  CHECK(other.Render(s, again) && again == px && r.Render(s, again) && again == px);
  // 金色的强光压下来仍是金色：红、绿的比例比逐通道截断时更接近原来的颜色
  const size_t core = At(s, 120, 90);
  CHECK(px[core + 2] > 225 && px[core] + 30 < px[core + 2] && px[core + 1] + 20 < old[core + 1]);
  // 离光远的底板不动
  CHECK(std::abs(px[At(s, 24, 60)] - old[At(s, 24, 60)]) <= 2);

  r.SetHeadroom(4.0f);
  CHECK(r.Render(s, again) && again.empty() && r.Extended().size() == px.size());
  float most = 0.0f;
  int beyond = 0;
  for (size_t i = 0; i < r.Extended().size(); i += 4) {
    const float v = std::max({FromHalf(r.Extended()[i]), FromHalf(r.Extended()[i + 1]), FromHalf(r.Extended()[i + 2])});
    most = std::max(most, v), beyond += v > 1.0f ? 1 : 0;
    CHECK(std::isfinite(v) && FromHalf(r.Extended()[i + 3]) <= 1.0f);
  }
  CHECK(most > 1.05f && most < 1.055f * std::pow(2.5f, 1.0f / 2.4f) && beyond > 50);
  // 暗处在两种输出里一样
  const size_t far = At(s, 24, 60);
  for (size_t c = 0; c < 3; ++c) CHECK(std::fabs(FromHalf(r.Extended()[far + c]) * 255.0f - px[far + 2 - c]) <= 1.1f);
  // 余量回到 1 就与普通输出相同；强度为 0 时不用扩展范围
  r.SetHeadroom(1.0f);
  CHECK(r.Render(s, again) && again == px && r.Extended().empty());
  r.SetHeadroom(std::numeric_limits<float>::quiet_NaN());
  CHECK(r.Render(s, again) && again == px);
  r.SetHeadroom(4.0f), s.hdr = 0.0f;
  CHECK(r.Render(s, again) && again == px && r.Extended().empty() && r.Peak() > 1.1f);
  // 关掉后回到原来的画法
  s.linear = false;
  CHECK(r.Render(s, again) && again == old && r.Peak() == 0.0f);
}

// 余量一点点增加时亮处连续变亮
void TestSteps() {
  Scene s = Glowing();
  s.linear = true, s.hdr = 1.0f;
  SceneRenderer r;
  Pixels px;
  CHECK(r.Render(s, px));
  const size_t core = At(s, 120, 90);
  float last = px[core + 2] / 255.0f;
  for (int i = 1; i <= 60; ++i) {
    r.SetHeadroom(1.0f + static_cast<float>(i) * 0.05f);
    CHECK(r.Render(s, px) && !r.Extended().empty());
    if (r.Extended().empty()) return;
    const float now = FromHalf(r.Extended()[core]);
    CHECK(now >= last - 0.004f && now <= last + 0.03f);
    last = now;
  }
  CHECK(last > 1.0f);
}

// 与各种效果一起用：结果确定、颜色不超过不透明度太多、没有坏值
void TestTogether() {
  for (int kind = 0; kind < 5; ++kind) {
    Scene s = Glowing(8.0f);
    s.linear = true, s.hdr = 1.0f;
    SceneHalo h{};
    h.x = 60, h.y = 30, h.rx = 80, h.ry = 50, h.color = Rgba{255, 90, 200, 255};
    s.halos = {h, h};
    s.halos[1].moving = true, s.halos[1].z = 30, s.halos[1].opacity = 0.5f;
    s.lights.push_back(SceneLight{Vec3{100, -60, 90}, 0, 0, LinearColor{9, 9, 9}});
    if (kind == 1) s.pixelate.cell = 4;
    if (kind == 2) s.elements[0].glass.thickness = 10, s.elements[0].glass.bend = 1, s.elements[0].glass.shine = 1, s.elements[0].glass.dispersion = 1, s.elements[0].glass.tint = 0.5f;
    if (kind == 3) s.elements[0].material.texture = SurfaceTexture::kHex, s.elements[0].material.texture_front = true, s.elements[0].material.dot_spacing = 8, s.elements[0].material.dot_radius = 1, s.elements[0].material.dot_strength = 0.8f;
    if (kind == 4) {
      auto art = std::make_shared<SpriteArt>();
      art->width = art->height = 1, art->palette = {Rgba{}, Rgba{255, 255, 255, 255}}, art->frames = {{1}};
      SceneSprite p{};
      p.art = art, p.x = 120, p.y = 60, p.half_w = p.half_h = 8, p.unit = 16, p.glow = LinearColor{3, 2, 1};
      s.sprites = {p};
    }
    SceneRenderer a, b;
    Pixels one, two;
    CHECK(a.Render(s, one) && b.Render(s, two) && one == two && a.Render(s, two) && one == two);
    a.SetHeadroom(3.0f);
    CHECK(a.Render(s, two) && a.Extended().empty() == (kind == 1));
    for (const uint16_t v : a.Extended()) if ((v & 0x7C00) == 0x7C00 || v > 0x4400) { CHECK(!"扩展范围的图里有坏值"); break; }
  }
}

void TestField() {
  const auto load = [](const std::string& hdr, SceneTheme& t) {
    std::string error;
    return LoadSceneTheme(R"({"version":1,"name":"x","materials":{"m":{"base":"#203040"}},"slots":{"panel":{"material":"m"}})" + hdr + "}", [](const std::string&, std::vector<uint8_t>&) { return false; }, t, error);
  };
  SceneTheme t;
  CHECK(load("", t) && !t.linear);
  CHECK(load(R"(,"hdr":{})", t) && t.linear && t.hdr == 0.5f);
  CHECK(load(R"(,"hdr":{"strength":0})", t) && t.linear && t.hdr == 0.0f);
  for (const char* bad : {R"(,"hdr":true)", R"(,"hdr":{"strength":2})", R"(,"hdr":{"strength":-1})", R"(,"hdr":{"level":1})", R"(,"hdr":{"strength":"1"})"}) CHECK(!load(bad, t));
}

}  // namespace

void RunDynamicRangeTests() {
  TestPlain();
  TestHighlight();
  TestSteps();
  TestTogether();
  TestField();
}
