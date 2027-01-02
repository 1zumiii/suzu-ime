// 会折射的模型：实心与薄片的判断、光线走向、带孔与凹形、混合材质、面数上限，以及没用到它的旧场景画面不变
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../src/mesh_tracer.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
using Pixels = std::vector<uint8_t>;
constexpr float kTau = 6.2831853f;

// 每 quad 四个顶点，按逆时针朝外
void Quad(Mesh& m, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { m.indices.insert(m.indices.end(), {a, b, c, a, c, d}); }
void EndPart(Mesh& m, LinearColor base, bool clear = false) {
  Mesh::Part p{};
  p.first_index = m.parts.empty() ? 0 : m.parts.back().first_index + m.parts.back().index_count;
  p.index_count = static_cast<uint32_t>(m.indices.size()) - p.first_index;
  p.material.base = base;
  p.glass.on = clear, p.glass.amount = clear ? 1.0f : 0.0f, p.glass.tint = base;
  m.parts.push_back(p);
}
uint32_t Point(Mesh& m, float x, float y, float z) {
  m.positions.push_back(Vec3{x, y, z});
  return static_cast<uint32_t>(m.positions.size() - 1);
}

// 上下左右首尾相接的网格：圆环，或两头收成一点的球
void AddTorus(Mesh& m, int around, int across, float big, float small) {
  const uint32_t first = static_cast<uint32_t>(m.positions.size()), n = static_cast<uint32_t>(across);
  for (int i = 0; i < around; ++i) {
    for (int j = 0; j < across; ++j) {
      const float a = kTau * static_cast<float>(i) / static_cast<float>(around), b = kTau * static_cast<float>(j) / static_cast<float>(across);
      Point(m, (big + small * std::cos(b)) * std::cos(a), (big + small * std::cos(b)) * std::sin(a), small * std::sin(b));
    }
  }
  for (uint32_t i = 0; i < static_cast<uint32_t>(around); ++i) {
    const uint32_t next = (i + 1) % static_cast<uint32_t>(around);
    for (uint32_t j = 0; j < n; ++j) Quad(m, first + i * n + j, first + next * n + j, first + next * n + (j + 1) % n, first + i * n + (j + 1) % n);
  }
}
void AddBall(Mesh& m, int around, int down, float r, int skip = 0) {  // skip：顶上少画几圈，留个口
  const uint32_t first = static_cast<uint32_t>(m.positions.size()), n = static_cast<uint32_t>(around);
  for (int j = 0; j <= down; ++j) {
    for (int i = 0; i < around; ++i) {
      const float a = kTau * static_cast<float>(i) / static_cast<float>(around), b = kTau * 0.5f * static_cast<float>(j) / static_cast<float>(down);
      Point(m, r * std::sin(b) * std::sin(a), r * std::cos(b), r * std::sin(b) * std::cos(a));
    }
  }
  for (uint32_t j = static_cast<uint32_t>(skip); j < static_cast<uint32_t>(down); ++j) {
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t k = (i + 1) % n, top = first + j * n, low = top + n;
      if (j > 0) m.indices.insert(m.indices.end(), {top + i, low + i, top + k});
      if (j + 1 < static_cast<uint32_t>(down)) m.indices.insert(m.indices.end(), {top + k, low + i, low + k});
    }
  }
}
// 沿 z 拉出来的多边形，凹的也行；caps 为前后两面的三角形
void AddPrism(Mesh& m, const std::vector<std::pair<float, float>>& outline, const std::vector<uint32_t>& caps, float half) {
  const uint32_t first = static_cast<uint32_t>(m.positions.size()), n = static_cast<uint32_t>(outline.size());
  for (const float z : {half, -half}) for (const auto& p : outline) Point(m, p.first, p.second, z);
  for (size_t i = 0; i < caps.size(); i += 3) {
    m.indices.insert(m.indices.end(), {first + caps[i], first + caps[i + 1], first + caps[i + 2]});
    m.indices.insert(m.indices.end(), {first + n + caps[i], first + n + caps[i + 2], first + n + caps[i + 1]});
  }
  for (uint32_t i = 0; i < n; ++i) Quad(m, first + i, first + n + i, first + n + (i + 1) % n, first + (i + 1) % n);
}
void AddBox(Mesh& m, float x, float y, float z) { AddPrism(m, {{-x, -y}, {x, -y}, {x, y}, {-x, y}}, {0, 1, 2, 0, 2, 3}, z); }

std::shared_ptr<Mesh> Ready(Mesh m) {
  auto out = std::make_shared<Mesh>(std::move(m));
  out->tracer = MeshTracer::Build(*out);
  return out;
}
const LinearColor kWhite{1, 1, 1}, kGrey{0.5f, 0.5f, 0.5f};

// 左黑右白的底板，模型悬在正中
Scene Stage(std::shared_ptr<const Mesh> mesh) {
  Scene s;
  s.width = 240, s.height = 160;
  s.ambient = LinearColor{1, 1, 1};
  for (int i = 0; i < 2; ++i) {
    SceneElement e{};
    e.rect = i == 0 ? RectF{0, 0, 120, 160} : RectF{120, 0, 240, 160};
    e.material.base = i == 0 ? LinearColor{0.01f, 0.01f, 0.01f} : LinearColor{0.8f, 0.8f, 0.8f};
    s.elements.push_back(e);
  }
  SceneModel m{};
  m.mesh = std::move(mesh), m.x = 120, m.y = 80, m.radius = 50;
  m.refract.on = true, m.refract.density = 0.0f;
  s.models.push_back(m);
  return s;
}
int At(const Scene& s, const Pixels& px, int x, int y, int c = 1) { return px[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)]; }

Pixels Draw(const Scene& s) {
  SceneRenderer r;
  Pixels px, again;
  CHECK(r.Render(s, px) && r.Render(s, again) && px == again);
  bool sound = px.size() == static_cast<size_t>(s.width) * static_cast<size_t>(s.height) * 4;
  for (size_t i = 0; i + 3 < px.size(); i += 4) sound = sound && px[i] <= px[i + 3] && px[i + 1] <= px[i + 3] && px[i + 2] <= px[i + 3];
  CHECK(sound);
  return px;
}
Pixels Without(Scene s) {
  s.models.clear();
  return Draw(s);
}

void TestSolids() {
  const auto all = [](const Mesh& m, bool solid) {
    const auto t = MeshTracer::Build(m);
    for (size_t i = 0; i < t->Count(); ++i) if (t->Solid(static_cast<int>(i)) != solid) return false;
    return true;
  };
  Mesh ring, ball, open, sheet, box;
  AddTorus(ring, 24, 12, 0.7f, 0.3f), EndPart(ring, kWhite);
  AddBall(ball, 24, 12, 1.0f), EndPart(ball, kWhite);
  AddBall(open, 24, 12, 1.0f, 4), EndPart(open, kWhite);
  Quad(sheet, Point(sheet, -0.7f, -0.7f, 0), Point(sheet, 0.7f, -0.7f, 0), Point(sheet, 0.7f, 0.7f, 0), Point(sheet, -0.7f, 0.7f, 0)), EndPart(sheet, kWhite);
  AddBox(box, 0.5f, 0.5f, 0.5f), EndPart(box, kWhite);
  CHECK(all(ring, true) && all(ball, true) && all(box, true) && all(open, false) && all(sheet, false));
  CHECK(!MeshTracer::Build(ring)->Convex() && MeshTracer::Build(ball)->Convex() && MeshTracer::Build(box)->Convex());
  // 面朝里的也认得出来
  for (size_t i = 0; i < ball.indices.size(); i += 3) std::swap(ball.indices[i + 1], ball.indices[i + 2]);
  const auto inside_out = MeshTracer::Build(ball);
  CHECK(all(ball, true) && inside_out->Flipped(0) && !MeshTracer::Build(box)->Flipped(0));
  // 求交与逐个三角形试的结果相同
  const auto t = MeshTracer::Build(ring);
  for (int i = 0; i < 400; ++i) {
    const float a = static_cast<float>(i) * 0.7f, b = static_cast<float>(i) * 0.37f;
    const Vec3 o{1.5f * std::cos(a), 1.5f * std::sin(a), 0.8f * std::sin(b)}, to{0.8f * std::cos(b), 0.6f * std::sin(a * 1.3f), 0.1f}, d = to - o;
    float near = 1e9f;
    for (size_t k = 0; k < ring.indices.size(); k += 3) {
      const Vec3 v = ring.positions[ring.indices[k]], e1 = ring.positions[ring.indices[k + 1]] - v, e2 = ring.positions[ring.indices[k + 2]] - v, p = Cross(d, e2);
      const float det = Dot(e1, p);
      if (std::fabs(det) < 1e-12f) continue;
      const Vec3 from = o - v, q = Cross(from, e1);
      const float u = Dot(from, p) / det, w = Dot(d, q) / det, at = Dot(e2, q) / det;
      if (u >= 0 && w >= 0 && u + w <= 1 && at > 1e-5f) near = std::min(near, at);
    }
    MeshTracer::Hit h;
    const bool hit = t->Closest(o, d, -1, h);
    CHECK(hit == (near < 1e9f) && (!hit || std::fabs(h.t - near) < 1e-3f));
  }
}

void TestPaths() {
  // 正对着的厚板：直直穿过去，只在两面各反射掉一点
  Mesh box;
  AddBox(box, 0.6f, 0.6f, 0.4f), EndPart(box, kGrey);
  Scene s = Stage(Ready(box));
  Pixels px = Draw(s), bare = Without(s);
  CHECK(At(s, px, 135, 80) > At(s, bare, 135, 80) - 25 && At(s, px, 105, 80) < 90 && At(s, px, 20, 20) == At(s, bare, 20, 20));
  // 夹着几个没有面积的三角形也一样
  Mesh odd = box;
  odd.indices.insert(odd.indices.end(), {0, 0, 1, 2, 2, 2}), odd.parts[0].index_count += 6;
  CHECK(Draw(Stage(Ready(odd))) == px);
  // 斜着放，画面错开一段
  s.models[0].rotation.y = 0.6f;
  px = Draw(s);
  CHECK(std::abs(At(s, px, 116, 80) - At(s, px, 124, 80)) < 40);
  // 高折射率的球把后面的画面左右颠倒，折射率为 1 时看不出有东西
  Mesh ball;
  AddBall(ball, 64, 32, 1.0f), EndPart(ball, kGrey);
  s = Stage(Ready(ball));
  s.models[0].refract.ior = 2.4f;
  px = Draw(s);
  CHECK(At(s, px, 105, 80) > At(s, px, 135, 80) + 60);
  s.models[0].refract.ior = 1.0f;
  px = Draw(s);
  for (int x = 80; x < 160; x += 8) CHECK(std::abs(At(s, px, x, 80) - At(s, bare, x, 80)) <= 3);
  // 染色：绿色的玻璃挡住红和蓝；越浓越深
  s.models[0].refract.ior = 1.5f, s.models[0].refract.density = 1.0f;
  s.models[0].refract.tinted = true, s.models[0].refract.tint = LinearColor{0.2f, 0.9f, 0.2f};
  px = Draw(s);
  CHECK(At(s, px, 135, 80, 1) > At(s, px, 135, 80, 0) + 60 && At(s, px, 135, 80, 1) > At(s, px, 135, 80, 2) + 60);
  const int light = At(s, px, 135, 80, 2);
  s.models[0].refract.density = 3.0f;
  CHECK(At(s, Draw(s), 135, 80, 2) < light);
  // 色散：黑白交界处红绿蓝错开，不开时各通道一致
  s.models[0].refract = SceneRefract{true, -1.0f, 2.0f, 0.0f, 0.0f, false, {}};
  const auto fringe = [&](const Pixels& p) {
    int most = 0;
    for (int x = 75; x < 165; ++x) most = std::max(most, std::abs(At(s, p, x, 80, 0) - At(s, p, x, 80, 2)));
    return most;
  };
  CHECK(fringe(Draw(s)) <= 3);
  s.models[0].refract.dispersion = 1.0f;
  CHECK(fringe(Draw(s)) > 20);
}

void TestHoles() {
  // 圆环的孔里就是后面的画面，环身不是
  Mesh ring;
  AddTorus(ring, 48, 24, 0.7f, 0.28f), EndPart(ring, kGrey);
  Scene s = Stage(Ready(ring));
  Pixels px = Draw(s), bare = Without(s);
  int same = 0, changed = 0;
  for (int y = 70; y < 90; ++y) for (int x = 110; x < 130; ++x) same += At(s, px, x, y) == At(s, bare, x, y);
  for (int x = 145; x < 165; ++x) changed += std::abs(At(s, px, x, 80) - At(s, bare, x, 80)) > 2;
  CHECK(same == 400 && changed > 12);
  // 侧着看，光要穿过两段环身
  s.models[0].rotation.y = 1.3f;
  CHECK(Draw(s) != bare);
  // 凹形：L 形的缺口里什么也没有
  Mesh corner;
  AddPrism(corner, {{-0.7f, -0.7f}, {0.7f, -0.7f}, {0.7f, -0.2f}, {-0.2f, -0.2f}, {-0.2f, 0.7f}, {-0.7f, 0.7f}}, {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 5}, 0.3f), EndPart(corner, kGrey);
  s = Stage(Ready(corner));
  CHECK(!s.models[0].mesh->tracer->Convex());
  px = Draw(s);
  CHECK(At(s, px, 140, 60) == At(s, bare, 140, 60));
  s.models[0].rotation = Vec3{0.5f, 0.7f, 0.0f}, s.models[0].bend_x = 0.6f, s.models[0].squash = Vec3{1.2f, 0.7f, 0.5f}, s.models[0].perspective = 1.0f;
  CHECK(Draw(s) != bare);
}

void TestOpenAndMixed() {
  // 单层与没封住的按薄玻璃画：背后的画面不挪位置，也不发黑
  Mesh open;
  AddBall(open, 32, 16, 1.0f, 5), EndPart(open, kWhite);
  Scene s = Stage(Ready(open));
  Pixels px = Draw(s), bare = Without(s);
  CHECK(At(s, px, 135, 90) > At(s, bare, 135, 90) * 3 / 4 && At(s, px, 105, 90) < 110);
  // 混合材质：不透光的底座挡住后面，透光的部分看得穿
  Mesh mixed;
  AddBox(mixed, 0.5f, 0.3f, 0.3f);
  for (Vec3& p : mixed.positions) p.y -= 0.5f;
  EndPart(mixed, LinearColor{0.6f, 0.05f, 0.05f});
  const size_t base = mixed.positions.size();
  AddBox(mixed, 0.4f, 0.3f, 0.3f);
  for (size_t i = base; i < mixed.positions.size(); ++i) mixed.positions[i].y += 0.3f;
  EndPart(mixed, kWhite, true);
  s = Stage(Ready(mixed));
  px = Draw(s);
  CHECK(At(s, px, 135, 65) > 150 && At(s, px, 110, 65) < 90);                                       // 上半透光
  CHECK(std::abs(At(s, px, 135, 105, 2) - At(s, px, 105, 105, 2)) < 12 && At(s, px, 135, 105, 2) > At(s, px, 135, 105, 1) + 60);  // 下半是红的
  // 场景写了 amount 就整个照它来
  s.models[0].refract.amount = 1.0f;
  CHECK(At(s, Draw(s), 105, 105, 2) < At(s, px, 105, 105, 2) - 40);
}

// 伸到画布空处的部分让窗口背后透出来，不画成黑块
void TestSeeThrough() {
  Mesh ball;
  AddBall(ball, 48, 24, 1.0f), EndPart(ball, kGrey);
  for (const bool solid : {true, false}) {
    if (!solid) {
      ball = Mesh{};
      AddTorus(ball, 32, 16, 0.7f, 0.28f), EndPart(ball, kGrey);
    }
    Scene s = Stage(Ready(ball));
    s.elements.clear();
    const Pixels px = Draw(s);
    int seen = 0, heavy = 0;
    for (int y = 30; y < 130; ++y) {
      for (int x = 70; x < 170; ++x) {
        if (At(s, px, x, y, 3) == 0) continue;
        ++seen, heavy += At(s, px, x, y, 3) > 128 && At(s, px, x, y, 1) < 24;
      }
    }
    CHECK(seen > 1000 && heavy * 50 < seen);
  }
}

// 接近面数上限、又占很大一块：降低采样照样画完，几帧之间结果不变
void TestHeavy() {
  Mesh ball;
  AddBall(ball, 100, 99, 1.0f);
  for (size_t i = 0; i < ball.positions.size(); ++i) {
    Vec3& p = ball.positions[i];
    p = p * (0.85f + 0.15f * std::sin(p.x * 9.0f) * std::cos(p.y * 7.0f));
  }
  EndPart(ball, kGrey);
  CHECK(ball.indices.size() > 58000 && ball.indices.size() <= 60000);
  Scene s = Stage(Ready(ball));
  CHECK(!s.models[0].mesh->tracer->Convex());
  s.width = 480, s.height = 480;
  s.elements[0].rect = RectF{0, 0, 240, 480}, s.elements[1].rect = RectF{240, 0, 480, 480};
  s.models[0].x = s.models[0].y = 240, s.models[0].radius = 230;
  const Pixels px = Draw(s), bare = Without(s);
  size_t changed = 0;
  for (size_t i = 1; i < px.size(); i += 4) changed += px[i] != bare[i];
  CHECK(changed > 80000);
  // 动过之后与从头画的相同
  SceneRenderer r;
  Pixels moved;
  CHECK(r.Render(s, moved));
  s.models[0].rotation.y = 0.4f;
  CHECK(r.Render(s, moved) && moved == Draw(s));
}

void PutU32(std::string& s, uint32_t v) {
  for (int i = 0; i < 4; ++i) s += static_cast<char>((v >> (8 * i)) & 0xFF);
}
std::string Glb(const Mesh& m, const std::string& extensions, const std::string& required = "") {
  std::string bin;
  for (const Vec3& p : m.positions) {
    for (const float f : {p.x, p.y, p.z}) {
      uint32_t u = 0;
      std::memcpy(&u, &f, 4);
      PutU32(bin, u);
    }
  }
  const size_t points = bin.size();
  for (const uint32_t i : m.indices) PutU32(bin, i);
  std::string js = std::string("{") + (required.empty() ? "" : "\"extensionsRequired\":[\"" + required + "\"],") +
      R"("scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],)"
      R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.2,0.5,0.9,1],"roughnessFactor":0.3},"extensions":{)" + extensions +
      R"(}}],"accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":)" + std::to_string(m.positions.size()) +
      R"(},{"bufferView":1,"componentType":5125,"type":"SCALAR","count":)" + std::to_string(m.indices.size()) +
      R"(}],"bufferViews":[{"buffer":0,"byteLength":)" + std::to_string(points) + R"(},{"buffer":0,"byteOffset":)" + std::to_string(points) +
      R"(,"byteLength":)" + std::to_string(bin.size() - points) + R"(}],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}]}";
  while (js.size() % 4 != 0) js += ' ';
  std::string out = "glTF";
  PutU32(out, 2), PutU32(out, static_cast<uint32_t>(28 + js.size() + bin.size())), PutU32(out, static_cast<uint32_t>(js.size())), PutU32(out, 0x4E4F534A);
  out += js;
  PutU32(out, static_cast<uint32_t>(bin.size())), PutU32(out, 0x004E4942);
  return out + bin;
}

void TestFiles() {
  Mesh ball;
  AddBall(ball, 24, 12, 2.0f);
  const std::string clear = R"("KHR_materials_transmission":{"transmissionFactor":0.9},"KHR_materials_ior":{"ior":1.7},"KHR_materials_dispersion":{"dispersion":0.4},)"
                            R"("KHR_materials_volume":{"thicknessFactor":1,"attenuationDistance":4,"attenuationColor":[0.2,0.9,0.4]})";
  const std::string textured = R"("KHR_materials_transmission":{"transmissionFactor":1,"transmissionTexture":{"index":0}})";
  std::string file, error;
  const SceneAssetLoader loader = [&](const std::string&, std::vector<uint8_t>& out) {
    out.assign(file.begin(), file.end());
    return true;
  };
  SceneTheme t;
  const auto load = [&](const std::string& extra) {
    return LoadSceneTheme(R"({"version":1,"name":"t","materials":{"a":{"base":"#808080"}},"slots":{"panel":{"material":"a"}},"models":[{"file":"m.glb","position":[0.5,0])" + extra + "}]}", loader, t, error);
  };
  const auto part = [&] { return t.models[0].mesh->parts[0].glass; };
  // 场景没写 refract：文件带不带透光的扩展，画出来一样
  const auto drawn = [&] {
    Scene s = Stage(t.models[0].mesh);
    s.models[0].refract = t.models[0].refract;
    return Draw(s);
  };
  file = Glb(ball, "");
  CHECK(load(""));
  const Pixels plain = drawn();
  for (const std::string& ext : {clear, textured}) {
    file = Glb(ball, ext);
    CHECK(load("") && !t.models[0].refract.on && t.models[0].mesh->tracer == nullptr && drawn() == plain);
  }
  // 写了就按文件里的值，一个长度单位按模型的半径折算
  file = Glb(ball, clear, "KHR_materials_transmission");
  CHECK(load(R"(,"refract":{})") && t.models[0].refract.on && t.models[0].mesh->tracer != nullptr && drawn() != plain);
  CHECK(part().on && std::fabs(part().amount - 0.9f) < 1e-5f && std::fabs(part().ior - 1.7f) < 1e-5f && std::fabs(part().dispersion - 0.4f) < 1e-5f && std::fabs(part().density - 0.5f) < 1e-3f);
  CHECK(load(R"(,"refract":{"amount":0.5,"ior":1.33,"dispersion":0.2,"density":2,"tint":"#FF0000"})") && t.models[0].refract.ior == 1.33f && t.models[0].refract.tinted && t.models[0].refract.tint.r == 1.0f);
  for (const char* bad : {R"("ior":0.5)", R"("amount":2)", R"("dispersion":-1)", R"("density":9)", R"("tint":"red")", R"("glow":1)"}) CHECK(!load(std::string(R"(,"refract":{)") + bad + "}"));
  // 透光属性带贴图：离不开它的文件和要折射的场景都说明白
  SuzuRenderModelGlass g{};
  char why[128];
  const auto check = [&] { return suzu_render_check_model(reinterpret_cast<const uint8_t*>(file.data()), file.size(), why, sizeof(why)); };
  const auto glass = [&] { return suzu_render_model_glass(reinterpret_cast<const uint8_t*>(file.data()), file.size(), &g); };
  CHECK(check() == 1 && glass() == 1 && g.transmits == 1 && std::fabs(g.ior - 1.7f) < 1e-5f && std::fabs(g.density - 0.5f) < 1e-3f && g.tint[1] > g.tint[0]);
  file = Glb(ball, textured);
  CHECK(!load(R"(,"refract":{})") && error.find("textures on transmission are not supported") != std::string::npos && check() == 0 && std::strstr(why, "texture") != nullptr);
  file = Glb(ball, textured, "KHR_materials_transmission");
  CHECK(!load("") && error.find("textures on transmission are not supported") != std::string::npos);
  file = Glb(ball, "", "KHR_materials_clearcoat");
  CHECK(!load("") && error.find("unsupported extension") != std::string::npos);
  file = Glb(ball, "");
  CHECK(glass() == 1 && g.transmits == 0 && g.amount == 1.0f && g.ior == 1.5f && g.tint[2] > g.tint[0]);
  file = "x";
  CHECK(glass() == 0 && suzu_render_model_glass(nullptr, 0, &g) == 0);
}

}  // namespace

void RunRefractionTests() {
  TestSolids();
  TestPaths();
  TestHoles();
  TestOpenAndMixed();
  TestSeeThrough();
  TestHeavy();
  TestFiles();
}
