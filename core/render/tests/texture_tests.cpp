// 模型和底板的贴图：颜色、凹凸、粗糙与金属、缩小后的样子、镂空、缺东西时的报错，以及铺好的贴图重复使用时画面不变
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../src/appearance/json_edit.h"
#include "../src/appearance/scene_editor.h"
#include "../src/surface_maps.h"
#include "suzu/render/scene_parts.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
using Pixels = std::vector<uint8_t>;
using Ink = std::function<std::array<uint8_t, 4>(int x, int y)>;

void Big(std::string& s, uint32_t v) { for (int i = 3; i >= 0; --i) s += static_cast<char>((v >> (8 * i)) & 0xFF); }
void Little(std::string& s, uint32_t v, int bytes = 4) { for (int i = 0; i < bytes; ++i) s += static_cast<char>((v >> (8 * i)) & 0xFF); }
void Chunk(std::string& s, const std::string& body) {  // body 含四个字的名称
  Big(s, static_cast<uint32_t>(body.size()) - 4), s += body;
  uint32_t c = 0xFFFFFFFFu;
  for (const char b : body) {
    c ^= static_cast<uint8_t>(b);
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  Big(s, ~c);
}
std::string Png(int w, int h, const Ink& ink, bool grey = false) {
  std::string raw, z = "\x78\x01", out("\x89PNG\r\n\x1a\n", 8), head = "IHDR";
  for (int y = 0; y < h; ++y) {
    raw += '\0';
    for (int x = 0; x < w; ++x) for (size_t c = 0; c < (grey ? 1u : 4u); ++c) raw += static_cast<char>(ink(x, y)[c]);
  }
  for (size_t at = 0; at < raw.size();) {
    const size_t n = std::min<size_t>(raw.size() - at, 65535);
    z += static_cast<char>(at + n == raw.size());
    Little(z, static_cast<uint32_t>(n), 2), Little(z, ~static_cast<uint32_t>(n), 2), z += raw.substr(at, n), at += n;
  }
  uint32_t a = 1, b = 0;
  for (const char c : raw) a = (a + static_cast<uint8_t>(c)) % 65521, b = (b + a) % 65521;
  Big(z, (b << 16) | a);
  Big(head, static_cast<uint32_t>(w)), Big(head, static_cast<uint32_t>(h)), head += std::string(grey ? "\x08\0\0\0\0" : "\x08\x06\0\0\0", 5);
  Chunk(out, head), Chunk(out, "IDAT" + z), Chunk(out, "IEND");
  return out;
}
Ink Plain(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return [=](int, int) { return std::array<uint8_t, 4>{r, g, b, a}; }; }

struct Sheet {
  std::string material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0}})";
  std::vector<std::string> images;
  float repeat = 1.0f;  // 横竖各铺几遍
  bool coords = true;
};
// 正对着看的一张方形薄片，左上角是贴图的左上角
std::vector<uint8_t> Glb(const Sheet& s) {
  std::string bin;
  const auto f = [&](float v) { uint32_t u; std::memcpy(&u, &v, 4), Little(bin, u); };
  for (const auto& p : {std::pair{-1.f, 1.f}, {-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}}) f(p.first), f(p.second), f(0.0f);
  for (const auto& p : {std::pair{0.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}, {1.f, 0.f}}) f(p.first * s.repeat), f(p.second * s.repeat);
  for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) Little(bin, i);
  std::string views = R"({"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteOffset":80,"byteLength":24})", images, textures;
  for (size_t i = 0; i < s.images.size(); ++i) {
    while (bin.size() % 4 != 0) bin += '\0';
    views += R"(,{"buffer":0,"byteOffset":)" + std::to_string(bin.size()) + R"(,"byteLength":)" + std::to_string(s.images[i].size()) + "}";
    bin += s.images[i];
    images += std::string(i > 0 ? "," : "") + R"({"mimeType":"image/png","bufferView":)" + std::to_string(3 + i) + "}";
    textures += std::string(i > 0 ? "," : "") + R"({"source":)" + std::to_string(i) + "}";
  }
  while (bin.size() % 4 != 0) bin += '\0';
  std::string json = R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0,"meshes":[{"primitives":[{"attributes":{"POSITION":0)" + std::string(s.coords ? R"(,"TEXCOORD_0":1)" : "") +
                     R"(},"indices":2,"material":0}]}],"materials":[)" + s.material + R"(],"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},)" +
                     R"({"bufferView":2,"componentType":5125,"count":6,"type":"SCALAR"}],"images":[)" + images + R"(],"textures":[)" + textures + R"(],"bufferViews":[)" + views + R"(],"buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}]}";
  while (json.size() % 4 != 0) json += ' ';
  std::string out = "glTF";
  Little(out, 2), Little(out, static_cast<uint32_t>(28 + json.size() + bin.size())), Little(out, static_cast<uint32_t>(json.size())), Little(out, 0x4E4F534A), out += json;
  Little(out, static_cast<uint32_t>(bin.size())), Little(out, 0x004E4942), out += bin;
  return {out.begin(), out.end()};
}
std::shared_ptr<Mesh> Load(const Sheet& s) {
  auto m = std::make_shared<Mesh>();
  std::string error;
  const std::vector<uint8_t> bytes = Glb(s);
  CHECK(LoadGlbMesh(bytes.data(), bytes.size(), *m, error));
  if (!error.empty()) std::cerr << error << "\n";
  return m;
}
std::string Why(const Sheet& s) {
  Mesh m;
  std::string error;
  const std::vector<uint8_t> bytes = Glb(s);
  return LoadGlbMesh(bytes.data(), bytes.size(), m, error) ? "" : error;
}

// 薄片正对着，只有环境光时看到的就是贴图的颜色
Scene Stage(std::shared_ptr<const Mesh> mesh, float radius = 60.0f) {
  Scene s;
  s.width = 160, s.height = 120, s.ambient = LinearColor{1, 1, 1};
  SceneModel m{};
  m.mesh = std::move(mesh), m.x = 80, m.y = 60, m.radius = radius;
  s.models.push_back(m);
  return s;
}
Pixels Draw(const Scene& s) {
  SceneRenderer r;
  Pixels px, again;
  CHECK(r.Render(s, px) && r.Render(s, again) && px == again);
  return px;
}
// 依次为 b、g、r、a
int At(const Scene& s, const Pixels& px, int x, int y, int c) { return px[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)]; }
bool Near(int a, int b, int by = 3) { return std::abs(a - b) <= by; }

void TestColor() {
  // 四个角各一种颜色，方向不能反
  Sheet sheet;
  sheet.images = {Png(64, 64, [](int x, int y) { return std::array<uint8_t, 4>{static_cast<uint8_t>(x < 32 ? 200 : 40), static_cast<uint8_t>(y < 32 ? 180 : 60), 90, 255}; })};
  const Scene s = Stage(Load(sheet));
  const Pixels px = Draw(s);
  CHECK(Near(At(s, px, 60, 40, 2), 200) && Near(At(s, px, 60, 40, 1), 180) && Near(At(s, px, 60, 40, 0), 90));
  CHECK(Near(At(s, px, 100, 40, 2), 40) && Near(At(s, px, 100, 40, 1), 180) && Near(At(s, px, 60, 80, 1), 60) && Near(At(s, px, 60, 80, 2), 200));
}

// 两块三角形拼起来的薄片，接缝上不能漏出小洞
void TestSeam() {
  for (const float radius : {24.0f, 31.0f, 47.3f, 58.0f}) {
    Scene s = Stage(Load(Sheet{R"({"pbrMetallicRoughness":{"metallicFactor":0}})", {}, 1.0f, false}), radius);
    for (const float turn : {0.0f, 0.2f, 0.7853982f}) {
      s.models[0].rotation.z = turn;
      const Pixels px = Draw(s);
      int least = 255;
      for (int y = 50; y < 70; ++y) for (int x = 70; x < 90; ++x) least = std::min(least, At(s, px, x, y, 3));
      CHECK(least == 255);
    }
  }
}

// 黑白细格缩小后是均匀的中间色，挪一点也不闪
void TestMips() {
  Sheet sheet;
  sheet.repeat = 6.0f;
  sheet.images = {Png(128, 128, [](int x, int y) { const uint8_t v = (x + y) % 2 == 0 ? 255 : 0; return std::array<uint8_t, 4>{v, v, v, 255}; })};
  Scene s = Stage(Load(sheet), 24.0f);
  const auto span = [&](const Pixels& px) {
    int lo = 255, hi = 0;
    for (int y = 52; y < 68; ++y) for (int x = 72; x < 88; ++x) lo = std::min(lo, At(s, px, x, y, 1)), hi = std::max(hi, At(s, px, x, y, 1));
    return std::pair{lo, hi};
  };
  const auto [lo, hi] = span(Draw(s));
  CHECK(hi - lo <= 2 && Near(lo, 188, 4));  // 按光的强弱平均，不是按色值
  s.models[0].x += 0.37f, s.models[0].rotation.x = 0.3f;
  const auto [lo2, hi2] = span(Draw(s));
  CHECK(hi2 - lo2 <= 3 && Near(lo, lo2, 4));
}

// 法线图往右偏的一侧，右边来的光照得更亮；上下同理，模型转过去也对
void TestNormals() {
  Sheet sheet;
  sheet.material = R"({"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1],"metallicFactor":0},"normalTexture":{"index":0}})";
  const auto side = [&](uint8_t r, uint8_t g, float lx, float ly, float turn) {
    sheet.images = {Png(8, 8, Plain(r, g, 220))};
    Scene s = Stage(Load(sheet));
    s.ambient = LinearColor{0.05f, 0.05f, 0.05f};
    s.models[0].rotation.z = turn;
    SceneLight l{};
    l.position = Vec3{80 + lx, 60 + ly, 120}, l.color = LinearColor{1, 1, 1};
    s.lights.push_back(l);
    return At(s, Draw(s), 80, 60, 1);
  };
  constexpr float kHalf = 3.14159265f;
  CHECK(side(200, 128, 300, 0, 0) > side(128, 128, 300, 0, 0) + 4 && side(56, 128, 300, 0, 0) + 4 < side(128, 128, 300, 0, 0));
  CHECK(side(128, 200, 0, -300, 0) > side(128, 56, 0, -300, 0) + 8);      // 绿的往上，y 朝上
  CHECK(side(200, 128, -300, 0, kHalf) > side(200, 128, 300, 0, kHalf) + 8);  // 转半圈后朝左
  // 强弱可调，0 即没有
  sheet.images = {Png(8, 8, Plain(200, 128, 220))};
  Scene s = Stage(Load(sheet)), flat = s;
  flat.models[0].relief = 0.0f;
  SceneLight l{};
  l.position = Vec3{400, 60, 120}, l.color = LinearColor{1, 1, 1};
  s.lights.push_back(l), flat.lights.push_back(l);
  CHECK(At(s, Draw(s), 80, 60, 1) > At(flat, Draw(flat), 80, 60, 1));
}

// 绿是粗糙度、蓝是金属。左半边抛光金属映出环境，右半边粗糙石头不映
void TestFinish() {
  Sheet sheet;
  sheet.material = R"({"pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1],"metallicRoughnessTexture":{"index":0}}})";
  sheet.images = {Png(64, 8, [](int x, int) { return x < 32 ? std::array<uint8_t, 4>{0, 20, 255, 255} : std::array<uint8_t, 4>{0, 240, 0, 255}; })};
  Scene s = Stage(Load(sheet));
  s.environment.intensity = 1.0f, s.environment.sky = s.environment.ground = s.environment.window = LinearColor{0.0f, 0.0f, 1.0f};
  const Pixels px = Draw(s);
  CHECK(At(s, px, 55, 60, 0) - At(s, px, 55, 60, 2) > 60);
  CHECK(At(s, px, 105, 60, 0) - At(s, px, 105, 60, 2) < 40);
}

void TestCutout() {
  Sheet sheet;
  sheet.material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0},"alphaMode":"MASK"})";
  const Ink half = [](int x, int) { return std::array<uint8_t, 4>{200, 200, 200, static_cast<uint8_t>(x < 32 ? 255 : 0)}; };
  sheet.images = {Png(64, 64, half)};
  Scene s = Stage(Load(sheet));
  Pixels px = Draw(s);
  CHECK(At(s, px, 55, 60, 3) == 255 && At(s, px, 105, 60, 3) == 0);
  sheet.material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0},"alphaMode":"BLEND"})";
  sheet.images = {Png(64, 64, Plain(200, 200, 200, 128))};
  s = Stage(Load(sheet)), px = Draw(s);
  CHECK(Near(At(s, px, 80, 60, 3), 128, 4));
  // 没说要镂空时，透明度不算数
  sheet.material = Sheet{}.material;
  s = Stage(Load(sheet)), px = Draw(s);
  CHECK(At(s, px, 80, 60, 3) == 255);
}

void TestRefusals() {
  Sheet sheet;
  sheet.images = {Png(8, 8, Plain(1, 2, 3))};
  CHECK(Why(sheet).empty());
  Sheet bad = sheet;
  bad.coords = false;
  CHECK(Why(bad).find("TEXCOORD_0") != std::string::npos);
  bad = sheet, bad.images = {"GIF89a........"};
  CHECK(Why(bad).find("PNG or JPEG") != std::string::npos);
  bad = sheet, bad.images[0].resize(bad.images[0].size() / 2);
  CHECK(!Why(bad).empty());
  bad = sheet;  // 文件头说有 10000 × 10000，不能照着去要内存
  bad.images[0].replace(16, 8, std::string("\0\0\x27\x10\0\0\x27\x10", 8));
  CHECK(Why(bad).find("too large") != std::string::npos);
  bad = sheet, bad.material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":7}}})";
  CHECK(!Why(bad).empty());
  bad = sheet, bad.material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":1}}})";
  CHECK(Why(bad).find("TEXCOORD_0") != std::string::npos);
  // 太大的自动减半，仍能用
  bad = sheet, bad.images = {Png(4096, 1100, Plain(90, 90, 90), true)};
  CHECK(Load(bad)->texels <= (size_t{4} << 20));
}

bool Theme(const std::string& json, const std::map<std::string, std::vector<uint8_t>>& files, SceneTheme& out, std::string& error) {
  return LoadSceneTheme(json, [&](const std::string& name, std::vector<uint8_t>& bytes) {
    const auto it = files.find(name);
    return it != files.end() && (bytes = it->second, true);
  }, out, error);
}

void TestThemes() {
  Sheet sheet;
  sheet.images = {Png(8, 8, Plain(100, 110, 120))};
  const std::map<std::string, std::vector<uint8_t>> files{{"wall.glb", Glb(sheet)}, {"bare.glb", Glb(Sheet{R"({"pbrMetallicRoughness":{"metallicFactor":0}})", {}, 1.0f, false})}};
  const auto make = [](const std::string& material, const std::string& model) {
    return R"({"version":1,"name":"t","materials":{"p":{"base":"#ffffff")" + material + R"(}},"slots":{"panel":{"material":"p"},"selected":{"material":"p"}},"models":[)" + model + "]}";
  };
  SceneTheme t;
  std::string error;
  CHECK(Theme(make(R"(,"texture":{"file":"wall.glb","size":80,"relief":2,"offset":[3,4]})", R"({"file":"wall.glb","position":[0,0],"texture":{"relief":0.5,"tile":true}})"), files, t, error));
  CHECK(t.panel.material.maps != nullptr && t.panel.material.map_size == 80.0f && t.panel.material.map_relief == 2.0f && t.models.at(0).texture_relief == 0.5f && t.models.at(0).texture_lay);
  // 没写 texture 的老写法要说清楚缺什么；没有贴图的文件铺不了底板
  CHECK(!Theme(make("", R"({"file":"wall.glb","position":[0,0]})"), files, t, error) && error.find("add \"texture\": {}") != std::string::npos);
  CHECK(Theme(make("", R"({"file":"bare.glb","position":[0,0]})"), files, t, error));
  CHECK(!Theme(make(R"(,"texture":{"file":"bare.glb"})", ""), files, t, error) && error.find("has no textures") != std::string::npos);
  CHECK(!Theme(make(R"(,"texture":{"file":"../wall.glb"})", ""), files, t, error) && !Theme(make(R"(,"texture":{"size":80})", ""), files, t, error) && !Theme(make(R"(,"texture":{"file":"wall.glb","scale":2})", ""), files, t, error));
}

// 铺过一次后接着用，与从头画的逐像素相同：挪动、换大小、盖住又露出来、灯光和底板在变
void TestReuse() {
  Sheet sheet;
  sheet.repeat = 2.0f;
  sheet.material = R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0},"normalTexture":{"index":1}})";
  const Ink dots = [](int x, int y) { const uint8_t v = static_cast<uint8_t>(40 + (x * 37 + y * 91) % 200); return std::array<uint8_t, 4>{v, static_cast<uint8_t>(255 - v), 120, 255}; };
  sheet.images = {Png(32, 32, dots), Png(32, 32, [](int x, int y) { return std::array<uint8_t, 4>{static_cast<uint8_t>(100 + x * 2), static_cast<uint8_t>(100 + y * 2), 230, 255}; })};
  const std::shared_ptr<Mesh> mesh = Load(sheet);
  Scene s = Stage(mesh, 40.0f);
  s.models[0].z = -5.0f, s.models[0].rotation.y = 0.4f;
  SceneLight l{};
  l.position = Vec3{20, 10, 60}, l.color = LinearColor{1, 1, 1};
  s.lights.push_back(l);
  for (int i = 0; i < 2; ++i) {
    SceneElement e{};
    e.rect = i == 0 ? RectF{50, 40, 140, 90} : RectF{60, 50, 90, 70};
    CHECK(UseSurfaceMaps(*mesh, e.material));
    e.material.base = LinearColor{0.8f, 0.8f, 0.8f}, e.material.map_size = 30.0f, e.corner = 6.0f;
    s.elements.push_back(e);
  }
  SceneRenderer warm;
  Pixels px;
  CHECK(warm.Render(s, px));
  const std::vector<std::function<void()>> steps{
      [&] { s.elements[1].rect = RectF{70, 50, 105, 70}; }, [&] { s.elements[1].rect.left = 72.5f; }, [&] { s.elements[0].rect = RectF{70, 40, 155, 100}; },
      [&] { s.elements[0].rect.right = 120; },              [&] { s.models[0].x += 7, s.models[0].y -= 3; },  [&] { s.models[0].x -= 60; },
      [&] { s.models[0].x += 60; },                         [&] { s.models[0].x += 0.5f; },                 [&] { s.models[0].rotation.y = 0.9f; },
      [&] { s.models[0].opacity = 0.6f; },                  [&] { s.models[0].bright = 1.8f; },             [&] { s.models[0].relief = 0.0f; },
      [&] { s.lights[0].position.x = 130; },                         [&] { s.elements[0].material.map_size = 44; },  [&] { s.elements[0].material.opacity = 0.7f; },
      [&] { s.elements[0].material.map_x = 4; },            [&] { s.models[0].z = 5; },                     [&] { s.width = 150; }};
  for (const auto& step : steps) {
    step();
    CHECK(warm.Render(s, px) && px == Draw(s));
  }
}

// 拉长时两头不动，中段按原来的疏密接着铺
void TestStretch() {
  Sheet sheet;
  sheet.images = {Png(8, 8, Plain(1, 1, 1))};
  const std::shared_ptr<Mesh> mesh = Load(sheet);
  SceneStretch how{};
  how.x = true, how.cut_x = {0.25f, 0.75f};
  float w = 0, h = 0;
  MeshHalf(*mesh, w, h);
  const auto widest = [](const Mesh& m) {
    float lo = 1e9f, hi = -1e9f;
    for (const TexCoord& c : m.coords) lo = std::min(lo, c.u), hi = std::max(hi, c.u);
    return hi - lo;
  };
  const auto plain = StretchMesh(*mesh, how, w * 3, h, false), laid = StretchMesh(*mesh, how, w * 3, h, true);
  CHECK(StretchMesh(*mesh, how, w, h, true) != nullptr);
  CHECK(plain != nullptr && laid != nullptr && plain->coords.size() == plain->positions.size() && laid->coords.size() == laid->positions.size());
  CHECK(std::fabs(widest(*plain) - 1.0f) < 1e-3f && std::fabs(widest(*laid) - 3.0f) < 1e-2f);
}

void TestEdits() {
  using namespace suzu::appearance;
  const auto edit = [](std::string& scene, const std::string& ops) {
    Value args = Object({{"scene", String(scene)}});
    Value list;
    std::string error;
    CHECK(suzu::render::json::Parse(ops, list, error));
    Set(args, "ops", std::move(list));
    Value out = SceneEdit(args);
    if (const Value* next = out.Find("scene"); next != nullptr) scene = next->string;
    return out;
  };
  std::string scene = R"({"version":1,"materials":{"p":{"base":"#112233","gradient":{"base":"#000000"}}},"slots":{"panel":{"material":"p"},"selected":{"material":"p"}},"models":[]})";
  Value out = edit(scene, R"([{"op":"part.add_model","file":"wall.glb","name":"w","texture":true},{"op":"material.map","slot":"panel","file":"marble.glb","size":90}])");
  CHECK(out.Find("error") == nullptr && out.Find("view")->Find("needs")->string == "4.2.0");
  const auto files = [](const Value& o) {
    std::string all;
    for (const Value& f : o.Find("view")->Find("files")->array) all += f.string + " ";
    return all;
  };
  CHECK(files(out) == "wall.glb marble.glb " && scene.find("#FFFFFF") != std::string::npos && scene.find("gradient\":{\"base\":\"#000000\"},\"texture") == std::string::npos);
  out = edit(scene, R"([{"op":"files.rename","from":"marble.glb","to":"model-1.glb"},{"op":"files.rename","from":"wall.glb","to":"model-2.glb"}])");
  CHECK(files(out) == "model-2.glb model-1.glb ");
  CHECK(edit(scene, R"([{"op":"material.map","slot":"selected","size":50}])").Find("error") != nullptr);  // 还没有贴图
  out = edit(scene, R"([{"op":"material.map","slot":"panel","file":""},{"op":"part.delete","part":[2,0]}])");
  CHECK(files(out).empty() && out.Find("view")->Find("needs")->string.empty());
}
}  // namespace

void RunTextureTests() {
  TestColor();
  TestSeam();
  TestMips();
  TestNormals();
  TestFinish();
  TestCutout();
  TestRefusals();
  TestThemes();
  TestReuse();
  TestStretch();
  TestEdits();
}
