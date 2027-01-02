// 沿用上一帧结果的各条近路：接着画的与重新画的一样，分几个线程画的一样，只重画一块时块里的也一样、块外的不动
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
namespace fs = std::filesystem;
using Pixels = std::vector<uint8_t>;

bool Read(const fs::path& path, std::vector<uint8_t>& bytes) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
bool Load(const fs::path& path, SceneTheme& theme) {
  std::vector<uint8_t> text;
  std::string error;
  const auto read = [&](const std::string& name, std::vector<uint8_t>& b) { return Read(path.parent_path() / name, b) || Read(fs::path(SUZU_RENDER_THEMES) / name, b); };
  return Read(path, text) && LoadSceneTheme({reinterpret_cast<const char*>(text.data()), text.size()}, read, theme, error);
}
TextMetrics Measure(std::string_view s, TextRole, float px, int) { return TextMetrics{static_cast<float>(s.size()) * px * 0.4f, px * 1.25f, px * 0.95f}; }

DisplayList Layout(const SceneTheme& theme, int chosen, float scale) {
  Appearance look;
  look.orientation = LayoutOrientation::kHorizontal, look.shadow_mode = ShadowMode::kNone;
  theme.ApplyTextColors(look.palette), theme.ApplyLayout(look);
  RenderPipelineConfig pipe;
  if (theme.has_layout_template) pipe.render_template.kind = theme.layout_template;
  CandidateSnapshot snap;
  for (int i = 0; i < 4; ++i) snap.candidates.push_back({std::to_string(i + 1), "abcd", ""});
  snap.highlighted = chosen;
  RenderSession session;
  return session.Build(snap, look, scale, Measure, &pipe);
}

// 取一帧的像素，8 位和半精度都按字节比
struct Shot {
  Pixels plain;
  std::vector<uint16_t> wide;
  void Draw(SceneRenderer& r, const Scene& s) {
    CHECK(r.Render(s, plain));
    wide = r.Extended();
  }
  bool operator==(const Shot& o) const { return plain == o.plain && wide == o.wide; }
  float At(size_t i) const {  // 白色为 255
    if (wide.empty()) return plain[i];
    const int e = (wide[i] >> 10) & 31, m = wide[i] & 1023;
    return 255.0f * (e == 0 ? std::ldexp(static_cast<float>(m), -24) : std::ldexp(1.0f + static_cast<float>(m) / 1024.0f, e - 15));
  }
};

void TestTheme(const fs::path& path, float headroom) {
  SceneTheme theme;
  CHECK(Load(path, theme));
  const DisplayList lists[2] = {Layout(theme, 0, 1.0f), Layout(theme, 2, 1.0f)};
  SceneMotionState motion;
  SceneFrame frame;
  SceneRenderer going, team, patch;
  Shot a, b, c, before;
  for (SceneRenderer* r : {&going, &team, &patch}) r->SetHeadroom(headroom);
  team.SetThreads(4);
  for (int i = 0; i < 8; ++i) {
    CHECK(BuildSceneWithMotion(lists[i < 3 ? 0 : 1], theme, 1.0f, 2.0 + i * 0.05, motion, false, frame));
    const Scene& s = frame.scene;
    a.Draw(going, s), b.Draw(team, s);
    CHECK(a == b);
    if (i % 3 == 1 && s.pixel == nullptr) {  // 像素装置的药液接着上一帧晃，重新画的本来就不同
      SceneRenderer fresh;
      fresh.SetHeadroom(headroom);
      Shot f;
      f.Draw(fresh, s);
      CHECK(a == f);
    }
    // 每帧换一块地方，块外应当还是上一帧
    const int x0 = s.width / 4 / 4 * 4 + i * 8, y0 = s.height / 4, x1 = x0 + s.width / 8 * 4, y1 = y0 + s.height / 2;
    before = c;
    patch.SetView(x0, y0, x1, y1);
    c.Draw(patch, s);
    if (i == 0 || s.pixel != nullptr || s.pixelate.cell > 1) {
      CHECK(a == c);
      continue;
    }
    int inside = 0, outside = 0;
    float most = 0.0f;
    for (int y = 0; y < s.height; ++y) {
      for (int x = 0; x < s.width; ++x) {
        const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4;
        const bool in = x >= x0 && x < x1 && y >= y0 && y < y1;
        for (size_t k = at; k < at + 4; ++k) {
          if (in) inside += c.At(k) != a.At(k), most = std::max(most, std::fabs(c.At(k) - a.At(k)));
          else outside += x < x0 - 4 || x >= x1 + 4 || y < y0 || y >= y1 ? c.At(k) != before.At(k) : 0;  // 左右会对齐到 4 的倍数
        }
      }
    }
    // 块外的光没有算进模糊，累加的零头不同，个别像素可以差一级
    CHECK(outside == 0 && most <= 1.0f && inside * 1000 <= (x1 - x0) * (y1 - y0) * 4);
  }
}

// 拉长过的模型比按半径算的大，转动时不重算整张，也不能留下上一帧的影子
void TestStretched() {
  SceneTheme theme;
  CHECK(Load(fs::path(SUZU_RENDER_THEMES) / "celestial_orrery.json", theme));
  SceneMotionState motion;
  SceneFrame frame;
  CHECK(BuildSceneWithMotion(Layout(theme, 0, 1.0f), theme, 1.0f, 1.0, motion, false, frame));
  Scene& s = frame.scene;
  CHECK(!s.models.empty());
  if (s.models.empty()) return;
  SceneModel& m = s.models[0];
  m.squash = Vec3{1.0f, 2.6f, 1.0f}, m.tight = true, m.opacity = 0.6f, m.glow = LinearColor{};
  SceneRenderer going;
  Shot a, f;
  for (int i = 0; i < 6; ++i) {
    m.rotation.z = 0.05f * static_cast<float>(i), m.y += 0.5f;
    a.Draw(going, s);
    SceneRenderer fresh;
    f.Draw(fresh, s);
    CHECK(a == f);
  }
}

// 绘境里拖动模型：每一步都重读主题再画。同一个模型文件还认得出，画出来的与重新画的一样，画布也不是每步都换大小
void TestDrag() {
  const fs::path path = fs::path(SUZU_RENDER_THEMES) / "celestial_orrery.json";
  SceneMotionState motion;
  SceneFrame frame;
  frame.roomy = true;
  SceneRenderer going;
  Shot a, f;
  SceneTheme last;
  CHECK(Load(path, last) && !last.models.empty());
  int resized = 0, width = 0, height = 0;
  for (int i = 0; i < 24; ++i) {
    SceneTheme theme;
    CHECK(Load(path, theme) && theme.models.size() == last.models.size());
    for (size_t k = 0; k < theme.models.size(); ++k) {
      CHECK(theme.models[k].mesh == last.models[k].mesh);
      theme.models[k].offset_x += static_cast<float>(i) * 1.5f, theme.models[k].offset_y -= static_cast<float>(i < 12 ? i : 24 - i);
    }
    CHECK(BuildSceneWithMotion(Layout(theme, 0, 1.0f), theme, 1.0f, 2.0 + i * 0.03, motion, false, frame));
    resized += i > 0 && (frame.scene.width != width || frame.scene.height != height);
    width = frame.scene.width, height = frame.scene.height;
    a.Draw(going, frame.scene);
    SceneRenderer fresh;
    f.Draw(fresh, frame.scene);
    CHECK(a == f);
    last = std::move(theme);
  }
  CHECK(resized <= 2);
}

// 模型在底板里挪到边上：留的一圈会超出底板，也不能越界，画出来的与重新画的一样。后面有没有发光的模型都走得到
void TestModelAtEdge() {
  SceneTheme theme;
  CHECK(Load(fs::path(SUZU_RENDER_THEMES) / "celestial_orrery.json", theme) && !theme.models.empty());
  if (theme.models.empty()) return;
  for (const bool glowing : {false, true}) {
    for (const auto& [dx, dy] : {std::pair{0.0f, 1.0f}, {0.0f, -1.0f}, {1.0f, 0.0f}, {-1.0f, 0.0f}}) {
      Scene s;
      s.width = 200, s.height = 200, s.ambient = LinearColor{1.0f, 1.0f, 1.0f};
      SceneElement plate;
      plate.rect = RectF{40.0f, 40.0f, 160.0f, 160.0f};
      s.elements = {plate};
      SceneModel m;
      m.mesh = theme.models[0].mesh, m.x = m.y = 100.0f, m.radius = 20.0f, m.z = 10.0f;
      if (glowing) s.models = {m}, s.models[0].z = 5.0f, s.models[0].glow = LinearColor{2.0f, 2.0f, 2.0f};
      s.models.push_back(m);
      SceneRenderer going;
      Shot a, f;
      for (int i = 0; i <= 60; i += 2) {
        s.models.back().x = 100.0f + dx * static_cast<float>(i), s.models.back().y = 100.0f + dy * static_cast<float>(i);
        a.Draw(going, s);
        SceneRenderer fresh;
        f.Draw(fresh, s);
        CHECK(a == f);
      }
    }
  }
}

// 普通和线性两种画布来回换，光斑不能取到另一种画布上一次留下的颜色
void TestHaloFormats() {
  Scene s;
  s.width = 120, s.height = 80;
  SceneHalo h;
  h.x = 60.0f, h.y = 40.0f, h.rx = 40.0f, h.ry = 30.0f, h.z = -50.0f;
  SceneRenderer going;
  Shot a, f;
  const auto draw = [&](bool linear, Rgba color) {
    h.color = color, s.halos = {h}, s.linear = linear;
    a.Draw(going, s);
    SceneRenderer fresh;
    f.Draw(fresh, s);
    CHECK(a == f);
  };
  const Rgba red{255, 0, 0, 255}, blue{0, 0, 255, 255};
  draw(false, red), draw(true, blue), draw(false, blue), draw(true, red);
}

}  // namespace

void RunRedrawTests() {
  for (const char* dir : {SUZU_RENDER_THEMES, SUZU_RENDER_SCENES}) {
    for (const fs::directory_entry& e : fs::directory_iterator(dir)) {
      if (e.path().extension() == ".json") TestTheme(e.path(), 1.0f);
    }
  }
  TestTheme(fs::path(SUZU_RENDER_THEMES) / "celestial_orrery.json", 2.0f);
  TestStretched();
  TestDrag();
  TestModelAtEdge();
  TestHaloFormats();
}
