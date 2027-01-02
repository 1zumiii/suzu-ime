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

namespace {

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
  // 网：格子中间是底色，格线处提亮。蜂窝左右相邻的两格之间有竖线
  m.dot_radius = 1;
  for (const SurfaceTexture kind : {SurfaceTexture::kSquare, SurfaceTexture::kHex}) {
    m.texture = kind;
    CHECK(r.Render(s, px));
    const int cx = static_cast<int>((s.elements[0].rect.left + s.elements[0].rect.right) / 2), cy = static_cast<int>((s.elements[0].rect.top + s.elements[0].rect.bottom) / 2);
    CHECK(PixelAt(s, px, cx + 10, cy, 1) > PixelAt(s, px, cx, cy, 1) + 30 && PixelAt(s, px, cx - 10, cy, 1) > PixelAt(s, px, cx, cy, 1) + 30);
  }
  // 不受光：打不打灯、环境光多少都是底色
  {
    Scene u = s;
    u.elements[0].material = SurfaceMaterial{};
    u.elements[0].material.base = LinearColor{0.2f, 0.2f, 0.2f};
    u.elements[0].material.lit = false;
    u.lights.clear();
    std::vector<uint8_t> flat, shone;
    u.ambient = LinearColor{1, 1, 1};
    CHECK(r.Render(u, flat));
    u.ambient = LinearColor{0.1f, 0.1f, 0.1f};
    CHECK(r.Render(u, shone) && std::abs(PixelAt(u, shone, 200, 80, 1) - PixelAt(u, flat, 200, 80, 1)) <= 1);
    u.elements[0].material.lit = true;
    CHECK(r.Render(u, shone) && PixelAt(u, shone, 200, 80, 1) < PixelAt(u, flat, 200, 80, 1) - 40);
  }
  // 挡在前面的网只遮光：亮处显出暗线，格子中间和透明度不变，全黑的地方看不出来
  m.texture = SurfaceTexture::kSquare;
  m.dot_strength = 0;
  CHECK(r.Render(s, px));
  const std::vector<uint8_t> bare = px;
  m.dot_strength = 0.5f, m.texture_front = true;
  CHECK(r.Render(s, px));
  const int mx = static_cast<int>((s.elements[0].rect.left + s.elements[0].rect.right) / 2), my = static_cast<int>((s.elements[0].rect.top + s.elements[0].rect.bottom) / 2);
  const size_t line = (static_cast<size_t>(my) * s.width + mx + 10) * 4, hole = (static_cast<size_t>(my) * s.width + mx) * 4;
  CHECK(px[line] < bare[line] * 0.6f && px[line + 3] == bare[line + 3] && px[hole] == bare[hole]);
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

// 选中框滑动时只重算碰得到的一块，结果必须与整张重算逐字节相同
void TestSceneSlide() {
  using namespace suzu::render;
  Scene s;
  s.width = 397, s.height = 171;
  s.ambient = LinearColor{0.5f, 0.55f, 0.6f};
  for (const RectF& r : {RectF{12, 14, 380, 150}, RectF{30.5f, 60, 120, 100}, RectF{150, 60, 240, 100}, RectF{30, 58, 120, 102}}) {
    SceneElement e{};
    e.rect = r, e.corner = 9, e.elevation = 3;
    e.material.base = LinearColor{0.3f, 0.2f, 0.4f}, e.material.metal = 0.5f, e.material.grain = 0.3f, e.material.thickness = 4;
    s.elements.push_back(e);
  }
  s.elements[0].material.dot_spacing = 9, s.elements[0].material.dot_radius = 1.2f, s.elements[0].material.dot_strength = 0.2f;
  SceneRenderer r;
  std::vector<uint8_t> px, fresh;
  CHECK(r.Render(s, px));
  for (int i = 1; i < 12; ++i) {
    s.elements[3].rect = RectF{30.0f + 26.7f * static_cast<float>(i), 58, 118.0f + 27.3f * static_cast<float>(i), 102.0f + static_cast<float>(i % 3) * 30.0f};
    SceneRenderer other;
    CHECK(r.Render(s, px) && r.LastFrameRebaked() && other.Render(s, fresh) && fresh == px);
  }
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

  // 留边按实际画出来的弧算：包得住，也不多留。会旋转的按整圈
  struct { float tilt, start, arc, trail; int count; } arcs[] = {
      {0.0f, 4.712389f, 1.5707963f, 0.0f, 1}, {0.0f, 0.0f, 3.1415927f, 0.0f, 1}, {0.6f, 2.0f, 1.2f, 0.0f, 1},
      {-0.4f, 5.5f, 2.0f, 1.0f, 1},           {0.3f, 1.0f, 2.0f, -1.0f, 1},      {0.0f, 0.2f, 0.3f, 0.0f, 2}};
  for (const auto& a : arcs) {
    Scene bare;
    bare.width = 400, bare.height = 400;
    SceneRing arc{};
    arc.x = 200, arc.y = 200, arc.rx = 150, arc.ry = 60, arc.width = 3, arc.color = Rgba{255, 255, 255, 255};
    arc.tilt = a.tilt, arc.start = a.start, arc.arc = a.arc, arc.trail = a.trail, arc.count = a.count;
    bare.rings.push_back(arc);
    std::vector<uint8_t> px;
    CHECK(r.Render(bare, px));
    float x0 = 400, y0 = 400, x1 = 0, y1 = 0;
    for (int y = 0; y < 400; ++y) {
      for (int x = 0; x < 400; ++x) {
        if (px[(static_cast<size_t>(y) * 400 + x) * 4 + 3] == 0) continue;
        x0 = std::min(x0, x + 0.0f), y0 = std::min(y0, y + 0.0f), x1 = std::max(x1, x + 1.0f), y1 = std::max(y1, y + 1.0f);
      }
    }
    const RectF box = SceneRingBounds(arc, false), whole = SceneRingBounds(arc, true);
    CHECK(x1 > x0 && x0 >= 200 + box.left && y0 >= 200 + box.top && x1 <= 200 + box.right && y1 <= 200 + box.bottom);
    const float slack = a.trail == 0.0f ? 4.0f : 40.0f;  // 拖尾的末端淡到看不见
    CHECK(x0 - (200 + box.left) < slack && y0 - (200 + box.top) < slack && 200 + box.right - x1 < slack && 200 + box.bottom - y1 < slack);
    CHECK(whole.left <= box.left && whole.right >= box.right && whole.top <= box.top && whole.bottom >= box.bottom && whole.left == -whole.right);
  }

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
  // 换颜色时：跟随用户配色的场景保留渐变的另一端，其他主题去掉渐变
  for (const bool user : {true, false}) {
    CHECK(load(std::string(R"({"version":1,"name":"u","colors":")") + (user ? "user" : "theme") +
               R"(","materials":{"p":{"base":"#FCFCFD","emission":{"color":"#FFFFFF"},"gradient":{"base":"#0000FF"}}},"slots":{"panel":{"material":"p"}}})"));
    SceneAdjust a{};
    a.recolor = true;
    a.panel = Rgba{255, 0, 0, 255};
    t.Adjust(a);
    const SurfaceMaterial& m = t.panel.material;
    CHECK(m.gradient == user && m.base.g == 0.0f && m.base_end.b == 1.0f && m.base_end.r == 0.0f);
    CHECK(m.emission_end.r == m.emission.r && m.emission_end.g == 0.0f);   // 另一端没写发光，跟着变
  }

  // 没有整块底板：跟随用户配色时，单独挑过颜色的输入码底板不跟着卡片换；其他情况一起换
  for (const bool user : {true, false}) {
    for (const bool own : {true, false}) {
      CHECK(load(std::string(R"({"version":1,"name":"u","colors":")") + (user ? "user" : "theme") +
                 R"(","materials":{"i":{"base":"#808894"},"h":{"base":")" + (own ? "#0000FF" : "#808894") +
                 R"("}},"slots":{"item":{"material":"i"},"header":{"material":"h"}}})"));
      SceneAdjust a{};
      a.recolor = true;
      a.panel = Rgba{255, 0, 0, 255};
      t.Adjust(a);
      CHECK(t.item.material.base.r == 1.0f && t.header.material.base.r == (user && own ? 0.0f : 1.0f));
    }
  }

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

// 前后：光环、光斑夹在模型和候选框之间时，各自挡住该挡的
void TestSceneDepth() {
  using namespace suzu::render;
  auto quad = [](LinearColor c) {
    auto m = std::make_shared<Mesh>();
    m->positions = {{-0.7f, -0.7f, 0}, {0.7f, -0.7f, 0}, {0.7f, 0.7f, 0}, {-0.7f, 0.7f, 0}};
    m->indices = {0, 1, 2, 0, 2, 3};
    Mesh::Part p{};
    p.index_count = 6;
    p.material.base = c;
    p.material.roughness = 1.0f;
    m->parts = {p};
    return m;
  };
  // 左边 x=60 在候选框外，右边 x=200 在候选框上；红模型，绿光斑
  Scene s;
  s.width = 300;
  s.height = 120;
  s.ambient = LinearColor{1, 1, 1};
  SceneElement panel{};
  panel.rect = RectF{120, 10, 290, 110};
  panel.material.base = LinearColor{0, 0, 1};
  s.elements.push_back(panel);
  const auto red = quad(LinearColor{1, 0, 0});
  for (float x : {60.0f, 200.0f}) {
    SceneModel m{};
    m.mesh = red;
    m.x = x;
    m.y = 60;
    m.radius = 30;
    s.models.push_back(m);
    SceneHalo h{};
    h.x = x;
    h.y = 60;
    h.rx = h.ry = 4000;  // 中间几乎不变淡
    h.color = Rgba{0, 255, 0, 255};
    s.halos.push_back(h);
  }
  s.halos.pop_back();
  SceneRenderer r;
  std::vector<uint8_t> px;
  auto top = [&](int x) {
    const uint8_t* p = &px[(60u * 300 + static_cast<size_t>(x)) * 4];
    return p[3] < 200 ? '-' : p[2] > 200 ? 'm' : p[1] > 200 ? 'h' : p[0] > 200 ? 'p' : '?';
  };
  auto draw = [&](float model, float halo) {
    for (SceneModel& m : s.models) m.z = model;
    s.halos[0].z = halo;
    CHECK(r.Render(s, px));
    std::string got{top(60), top(200), top(260)};  // 只有模型、模型和候选框、只有候选框
    // 与从头画的逐字节相同，缓存没有留下旧的先后
    std::vector<uint8_t> fresh;
    CHECK(SceneRenderer().Render(s, fresh) && fresh == px);
    return got;
  };
  CHECK(draw(5, -20) == "mmp");
  CHECK(draw(5, 3) == "mmh");
  CHECK(draw(5, 8) == "hhh");
  CHECK(draw(-5, 3) == "hhh");
  CHECK(draw(-5, -20) == "mpp");
  CHECK(draw(-30, -20) == "hpp");
  CHECK(draw(5, -20) == "mmp");
  // 会动的光斑不进缓存层，先后一样
  s.halos[0].moving = true;
  CHECK(draw(-30, -20) == "hpp" && draw(-5, -20) == "mpp" && draw(5, 3) == "mmh");

  // 光环绕着自己的深度转：前半圈盖住 z 差不到 10 的模型，移远了整圈在前或在后
  s.halos.clear();
  s.models.resize(1);
  s.models[0].x = 200;
  SceneRing ring{};
  ring.x = 200;
  ring.y = 60;
  ring.rx = 60;
  ring.ry = 10;
  ring.width = 6;
  ring.color = Rgba{0, 255, 0, 255};
  s.rings.push_back(ring);
  auto halves = [&](float model, float z) {
    s.models[0].z = model;
    s.rings[0].z = z;
    CHECK(r.Render(s, px));
    auto green = [&](int y) { return px[(static_cast<size_t>(y) * 300 + 200) * 4 + 1] > 150; };
    return std::string{green(50) ? 'b' : '-', green(70) ? 'f' : '-'};
  };
  CHECK(halves(5, 0) == "-f" && halves(11, 0) == "--" && halves(5, 16) == "bf" && halves(-5, 0) == "-f" && halves(-5, 11) == "bf" && halves(5, -11) == "--");
}

int CAsset(void* ud, const char* name, SuzuRenderBytes* out) {
  ++*static_cast<int*>(ud);
  (void)name;
  const uint8_t junk[4] = {1, 2, 3, 4};
  suzu_render_bytes_assign(out, junk, sizeof(junk));
  return 1;
}

void TestSceneCApi() {
  const std::string json =
      R"({"version":1,"name":"T","materials":{"p":{"base":"#204060"},"s":{"base":"#E0A030"}},)"
      R"("slots":{"panel":{"material":"p","elevation":6},"selected":{"material":"s","lift":3}},)"
      R"("lights":[{"position":[0.5,-1,80],"motion":{"amplitude":[0.2,0],"period":4}}],)"
      R"("halos":[{"color":"#FF0000"}],"text":{"text":"#010203"}})";
  char error[128];
  int reads = 0;
  CHECK(suzu_render_scene_load("{", 1, CAsset, &reads, error, sizeof(error)) == nullptr && error[0] != '\0');
  const std::string model = json.substr(0, json.size() - 1) + R"(,"models":[{"file":"a.glb","position":[0,0]}]})";
  char tiny[8];
  CHECK(suzu_render_scene_load(model.data(), model.size(), CAsset, &reads, tiny, sizeof(tiny)) == nullptr);
  CHECK(reads == 1 && std::strlen(tiny) == 7);
  CHECK(suzu_render_check_model(nullptr, 0, error, sizeof(error)) == 0 && error[0] != '\0');

  SuzuRenderScene* scene = suzu_render_scene_load(json.data(), json.size(), nullptr, nullptr, error, sizeof(error));
  CHECK(scene != nullptr);
  if (scene == nullptr) { std::cerr << error << "\n"; return; }
  SuzuRenderSceneInfo info{};
  CHECK(suzu_render_scene_info(scene, &info) == 0);  // 没填 struct_size
  info.struct_size = sizeof(info);
  CHECK(suzu_render_scene_info(scene, &info) == 1);
  CHECK(info.animated && !info.has_template && !info.user_colors && info.has_panel && info.panel_color.b == 0x60);
  CHECK(std::string(info.name_utf8) == "T");

  SuzuRenderBuildConfig cfg;
  suzu_render_default_config(&cfg);
  cfg.dpi_scale = 2.0f;
  const SuzuRenderRgba label = cfg.label_color;
  CHECK(suzu_render_scene_text_colors(scene, &cfg) == 1);
  CHECK(cfg.text_color.r == 1 && cfg.text_color.b == 3 && cfg.label_color.r == label.r);

  SuzuRenderSceneAdjust adjust{};
  adjust.struct_size = sizeof(adjust);
  adjust.light = adjust.shadow = 1.0f;
  SuzuRenderScene* still = suzu_render_scene_adjust(scene, &adjust);
  CHECK(still != nullptr && suzu_render_scene_info(still, &info) == 1 && !info.animated);
  CHECK(suzu_render_scene_info(scene, &info) == 1 && info.animated);

  SuzuRenderSession* s = suzu_render_session_create();
  const SuzuRenderCandidate cands[] = {{"1", "one", nullptr}, {"2", "two", nullptr}};
  SuzuRenderFrameView view{};
  CHECK(suzu_render_build(s, &cfg, "", cands, 2, 0, CMeasure, nullptr, &view) == 1);
  int consumed = 0, text = 0;
  for (size_t i = 0; i < view.command_count; ++i) {
    if (suzu_render_scene_consumes(&view.commands[i])) ++consumed;
    else if (view.commands[i].kind == 2) ++text;
  }
  CHECK(consumed >= 3 && text >= 4);
  SuzuRenderList* list = suzu_render_list_copy(s);
  const int panel_w = view.panel_w, canvas_w = view.canvas_w;
  CHECK(suzu_render_build(s, &cfg, "", cands, 1, 0, CMeasure, nullptr, &view) == 1);  // 副本不受影响

  SuzuRenderSceneCanvas* canvas = suzu_render_scene_canvas_create();
  SuzuRenderSceneImage image{};
  image.struct_size = sizeof(image);
  CHECK(suzu_render_scene_draw(canvas, list, scene, 2.0f, 0.5, 0, &image) == 1);
  CHECK(image.width >= canvas_w && !image.clipped);
  CHECK(image.pbgra_size == static_cast<size_t>(image.width) * image.height * 4);
  const size_t limit = static_cast<size_t>(canvas_w) * image.height;
  const int full_w = image.width;
  CHECK(suzu_render_scene_draw(canvas, list, scene, 2.0f, 0.5, limit, &image) == 1);
  CHECK(full_w == canvas_w || (image.clipped && image.pbgra_size <= limit * 4));
  CHECK(suzu_render_scene_draw(canvas, nullptr, scene, 2.0f, 0, 0, &image) == 0);
  // 只重画左上一块：块里跟着时间走，块外不动
  CHECK(suzu_render_scene_draw(canvas, list, scene, 2.0f, 0.5, 0, &image) == 1);
  const std::vector<uint8_t> first(image.pbgra, image.pbgra + image.pbgra_size);
  const SuzuRenderRectF corner{0, 0, 40, 30};
  suzu_render_scene_canvas_set_threads(canvas, 2);
  suzu_render_scene_canvas_set_view(canvas, &corner);
  CHECK(suzu_render_scene_draw(canvas, list, scene, 2.0f, 0.9, 0, &image) == 1);
  const size_t below = static_cast<size_t>(image.origin_y + 40) * image.width * 4;
  CHECK(image.pbgra_size == first.size() && std::equal(first.begin() + static_cast<std::ptrdiff_t>(below), first.end(), image.pbgra + below));
  suzu_render_scene_canvas_set_view(nullptr, &corner), suzu_render_scene_canvas_set_threads(nullptr, 2);

  CHECK(suzu_render_scene_text_lift(scene, 1, 2.0f) == 6.0f && suzu_render_scene_text_lift(scene, 0, 2.0f) == 0.0f);
  std::vector<SuzuRenderHitRegion> hits(suzu_render_list_hit_regions(list, nullptr, 0));
  CHECK(hits.size() > 4 && suzu_render_list_hit_regions(list, hits.data(), hits.size()) == hits.size());
  CHECK(!hits.empty() && hits[0].kind == 1 && hits[0].rect.right - hits[0].rect.left == panel_w);
  SuzuRenderScenePart parts[1];
  CHECK(suzu_render_scene_parts(list, scene, 2.0f, parts, 1) == 2 && parts[0].kind == 4);

  SuzuRenderList* notice = suzu_render_list_notice(64, 48, 14.0f, 0);
  CHECK(suzu_render_scene_draw(canvas, notice, scene, 2.0f, 0, 0, &image) == 1 && image.width >= 64);
  CHECK(suzu_render_list_notice(0, 48, 14.0f, 0) == nullptr);

  suzu_render_list_destroy(notice);
  suzu_render_list_destroy(list);
  suzu_render_scene_canvas_destroy(canvas);
  suzu_render_session_destroy(s);
  suzu_render_scene_destroy(still);
  suzu_render_scene_destroy(scene);
}

}  // namespace

void RunSceneTests() {
  TestSceneEmitterLightsSurroundings();
  TestSceneCacheAndShadow();
  TestSceneWithoutLights();
  TestSceneOverlays();
  TestGlbImport();
  TestSceneModelRepaint();
  TestSceneSlide();
  TestSceneLimits();
  TestSceneThemeStrictAndBinding();
  TestSceneDepth();
  TestSceneCApi();
  RunSceneGlowTests();
  RunSurroundingsTests();
  RunRefractionTests();
  RunTextureTests();
  RunRayShadowTests();
  RunGroupTests();
  RunDynamicRangeTests();
  RunParticleTests();
  RunPixelTests();
}
