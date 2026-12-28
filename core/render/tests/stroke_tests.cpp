#include "suzu/render/stroke.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "suzu/render/c_api.h"
#include "suzu/render/image_ops.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {

using namespace suzu::render;

struct Picture {
  int w = 0, h = 0;
  std::vector<float> k;
  float At(int x, int y) const { return k[static_cast<size_t>(y) * w + x]; }
  float Sum() const {
    float s = 0.0f;
    for (float v : k) s += v;
    return s;
  }
};

Picture Draw(int w, int h, float corner, const SegmentedStroke& s, bool chamfer = false) {
  Picture p{w, h, {}};
  RasterizeLoops(BuildSegmentedStroke(RectF{0, 0, float(w), float(h)}, corner, chamfer, s), 0, 0, w, h, p.k);
  return p;
}

void TestStrokeUniformMatchesRing() {
  // 八段一样粗时与普通圆角描边的面积相同，不管占比怎么分
  for (float span : {0.0f, 0.5f, 0.8f, 1.0f}) {
    SegmentedStroke s;
    s.sides.fill(3.0f), s.corners.fill(3.0f), s.spans.fill(span);
    const float ring = 120.0f * 60 - 114.0f * 54 - (4.0f - 3.14159265f) * (100.0f - 49.0f);
    CHECK(std::fabs(Draw(120, 60, 10, s).Sum() - ring) < 2.0f);
    CHECK(std::fabs(Draw(120, 60, 0, s).Sum() - (120.0f * 60 - 114 * 54)) < 0.5f);
    // 描边比圆角还厚：内侧成直角
    s.sides.fill(12.0f), s.corners.fill(12.0f);
    CHECK(std::fabs(Draw(120, 60, 6, s).Sum() - (120.0f * 60 - 96 * 36 - (4.0f - 3.14159265f) * 36)) < 2.0f);
  }
}

void TestStrokeSingleSide() {
  SegmentedStroke s;
  s.sides = {0, 0, 0, 4};
  s.spans.fill(1.0f);
  // 直角、占满：整条左边，两头不斜切
  CHECK(std::fabs(Draw(80, 40, 0, s).Sum() - 160.0f) < 0.5f);
  s.spans[3] = 0.5f;
  Picture p = Draw(80, 40, 0, s);
  CHECK(std::fabs(p.Sum() - 80.0f) < 0.5f);
  CHECK(p.At(1, 20) > 0.99f && p.At(1, 8) < 0.01f && p.At(1, 31) < 0.01f && p.At(5, 20) < 0.01f && p.At(78, 20) < 0.01f);
  // 圆头不加长，只磨掉四个尖
  s.round = true;
  p = Draw(80, 40, 0, s);
  CHECK(std::fabs(p.Sum() - (80.0f - (16.0f - 3.14159265f * 4.0f))) < 0.5f);
  // 角上没有粗细时，边占得越多越长
  float last = 0.0f;
  for (float span : {0.2f, 0.4f, 0.6f, 0.8f, 1.0f}) {
    s.spans[3] = span;
    const float sum = Draw(80, 40, 8, s).Sum();
    CHECK(sum > last);
    last = sum;
  }
}

void TestStrokeCorners() {
  // 只画左上角：占比越小角越长，跨过起点不断开
  SegmentedStroke s;
  s.corners = {4, 0, 0, 0};
  s.spans.fill(0.5f);
  for (bool chamfer : {false, true}) {
    const Picture p = Draw(80, 40, 8, s, chamfer);
    CHECK(p.At(79, 1) < 0.01f && p.At(1, 39) < 0.01f && p.At(12, 1) > 0.99f && p.At(1, 9) > 0.99f);
    CHECK(BuildSegmentedStroke(RectF{0, 0, 80, 40}, 8, chamfer, s).size() == 1);
  }
  // 对角两个角：两条互不相连
  s.corners = {4, 0, 2, 0};
  CHECK(BuildSegmentedStroke(RectF{0, 0, 80, 40}, 8, false, s).size() == 2);
  s.corners = {};
  CHECK(!s.Visible() && BuildSegmentedStroke(RectF{0, 0, 80, 40}, 8, false, s).empty());
  // 极端取值不越界、不出现非数
  s.sides = {100, 0.1f, 100, 3}, s.corners = {0, 50, 1, 0};
  for (float corner : {0.0f, 3.0f, 500.0f}) {
    for (float v : Draw(9, 5, corner, s).k) CHECK(v >= 0.0f && v <= 1.0f);
  }
}

void TestStrokeTheme() {
  const char* json = R"({"version":1,"name":"t","materials":{"m":{"base":"#FFFFFF"}},"ambient":{"color":"#FFFFFF","intensity":1},
    "slots":{"panel":{"material":"m","outline":{"colors":["#FF0000"],"width":2,"segments":{"sides":[0,0,0,4],"corners":[0,0,0,0],"spans":[1,1,1,0.5],"caps":"round"}}}}})";
  auto none = [](const std::string&, std::vector<uint8_t>&) { return false; };
  SceneTheme t;
  std::string error;
  CHECK(LoadSceneTheme(json, none, t, error));
  const SceneOutline& o = t.panel.outline;
  CHECK(o.segmented && o.stroke.round && o.stroke.sides[3] == 4.0f && o.stroke.spans[3] == 0.5f && o.stroke.corners[0] == 0.0f);
  std::string bad = json;
  bad.replace(bad.find("0.5]"), 4, "1.5]");
  CHECK(!LoadSceneTheme(bad, none, t, error) && error.find("segments.spans") != std::string::npos);

  Scene s;
  s.width = 80, s.height = 40;
  SceneElement e;
  e.rect = RectF{0, 0, 80, 40};
  e.material.base = LinearColor{1, 1, 1};
  e.outline = o;
  s.elements.push_back(e);
  s.ambient = LinearColor{1, 1, 1};
  SceneRenderer r;
  std::vector<uint8_t> px;
  CHECK(r.Render(s, px));
  auto green = [&](int x, int y) { return px[(static_cast<size_t>(y) * 80 + x) * 4 + 1]; };
  CHECK(green(1, 20) < 8 && green(1, 3) > 247 && green(40, 1) > 247 && green(78, 20) > 247);

  // 色标的位置：红到绿的过渡挤在 0.6 和 0.8 之间
  const char* ramp = R"({"version":1,"name":"t","materials":{"m":{"base":"#FFFFFF"}},"slots":{"panel":{"material":"m","outline":{"colors":["#FF0000","#00FF00"],"stops":[0.6,0.8],"width":3}}}})";
  CHECK(LoadSceneTheme(ramp, none, t, error) && t.panel.outline.placed);
  s.elements[0].outline = t.panel.outline;
  CHECK(r.Render(s, px));
  CHECK(green(4, 1) < 8 && green(44, 1) < 8 && green(56, 1) > 90 && green(56, 1) < 165 && green(70, 1) > 247);
  bad = ramp;
  bad.replace(bad.find("0.6,0.8"), 7, "0.8,0.6");
  CHECK(!LoadSceneTheme(bad, none, t, error) && error.find("outline.stops") != std::string::npos);
  bad.replace(bad.find("0.8,0.6"), 7, "0.8");
  CHECK(!LoadSceneTheme(bad, none, t, error));
}

// 四个角各自的圆角：分段描边、场景形状和投影蒙版都照它画
void TestUnevenCorners() {
  const Corners c{0, 16, 0, 0};
  std::vector<float> k;
  SegmentedStroke line;
  line.sides.fill(3), line.corners.fill(3), line.spans.fill(1);
  RasterizeLoops(BuildSegmentedStroke(RectF{0, 0, 80, 40}, c, false, line), 0, 0, 80, 40, k);
  CHECK(k[0] > 0.9f && k[79] < 0.01f && k[39 * 80] > 0.9f && k[39 * 80 + 79] > 0.9f && k[20 * 80 + 40] < 0.01f);

  Scene s;
  s.width = 80, s.height = 40;
  SceneElement e;
  e.rect = RectF{0, 0, 80, 40}, e.corner = 16, e.corners = c, e.split = true;
  e.material.base = LinearColor{1, 1, 1};
  s.elements.push_back(e);
  s.ambient = LinearColor{1, 1, 1};
  SceneRenderer r;
  std::vector<uint8_t> px;
  CHECK(r.Render(s, px));
  auto alpha = [&](int x, int y) { return px[(static_cast<size_t>(y) * 80 + x) * 4 + 3]; };
  CHECK(alpha(0, 0) > 250 && alpha(79, 0) < 5 && alpha(0, 39) > 250 && alpha(79, 39) > 250);

  int pad = 0;
  const std::vector<uint8_t> mask = BlurredRoundedRectMask(80, 40, c, 0.0f, pad);
  const size_t w = static_cast<size_t>(80 + pad * 2);
  CHECK(mask[static_cast<size_t>(pad) * w + pad] > 250 && mask[static_cast<size_t>(pad) * w + pad + 79] < 5);

  // 自己指定的投影：有颜色、按给的方向偏，自己身上不沾
  s.width = 120, s.height = 80;
  s.elements[0].rect = RectF{20, 20, 80, 50};
  SceneShadow& w2 = s.elements[0].shadow;
  w2.on = true, w2.color = Rgba{255, 0, 0, 255}, w2.opacity = 1.0f, w2.blur = 0.0f, w2.dx = 10.0f, w2.dy = 10.0f;
  CHECK(r.Render(s, px));
  auto at = [&](int x, int y) { return &px[(static_cast<size_t>(y) * 120 + x) * 4]; };
  CHECK(at(85, 55)[2] > 250 && at(85, 55)[1] < 5 && at(85, 55)[3] > 250 && at(10, 35)[3] == 0 && at(50, 35)[1] > 250);
  w2.blur = 12.0f, w2.dx = w2.dy = 0.0f;
  CHECK(r.Render(s, px) && at(82, 35)[3] > at(88, 35)[3] && at(88, 35)[3] > 0 && at(95, 35)[3] == 0 && SceneElementMargin(s.elements[0], s.lights) == 13.0f);
}

// 填充的色标：绿色排在 0.3，底板和发光都照这个位置
void TestFillStops() {
  const char* json = R"({"version":1,"name":"t","materials":{"m":{"base":"#FF0000","gradient":{"angle":0,"base":"#0000FF","colors":["#FF0000","#00FF00","#0000FF"],"stops":[0,0.3,1]}}},
    "ambient":{"color":"#FFFFFF","intensity":1},"slots":{"panel":{"material":"m"}}})";
  auto none = [](const std::string&, std::vector<uint8_t>&) { return false; };
  SceneTheme t;
  std::string error;
  CHECK(LoadSceneTheme(json, none, t, error) && t.panel.material.stops == 3);
  for (float grain : {0.0f, 0.5f}) {
    Scene s;
    s.width = 100, s.height = 40;
    SceneElement e;
    e.rect = RectF{0, 0, 100, 40};
    e.material = t.panel.material, e.material.grain = grain;
    s.elements.push_back(e);
    s.ambient = LinearColor{1, 1, 1};
    SceneRenderer r;
    std::vector<uint8_t> px;
    CHECK(r.Render(s, px));
    auto at = [&](int x) { return &px[(static_cast<size_t>(20) * 100 + x) * 4]; };
    CHECK(at(2)[2] > 230 && at(30)[1] > 230 && at(30)[2] < 60 && at(97)[0] > 230 && at(97)[1] < 80);
  }
  std::string bad = json;
  bad.replace(bad.find("0,0.3,1"), 7, "0,0.3");
  CHECK(!LoadSceneTheme(bad, none, t, error) && error.find("gradient.stops") != std::string::npos);
}

void TestStrokeCApi() {
  SuzuRenderSegmentedStroke s{};
  s.struct_size = sizeof(s);
  s.rect = {0, 0, 80, 40};
  s.corner = 8;
  for (float& w : s.sides) w = 2;
  for (float& w : s.corners) w = 2;
  for (float& w : s.spans) w = 0.8f;
  std::vector<SuzuRenderPathPoint> points(suzu_render_segmented_stroke(&s, nullptr, 0));
  CHECK(points.size() > 16 && suzu_render_segmented_stroke(&s, points.data(), points.size()) == points.size());
  int loops = 0;
  for (const auto& p : points) loops += p.start != 0;
  CHECK(loops == 2);
  // 左上角改成直角，轮廓就走到角尖上
  const auto sharp = [](const std::vector<SuzuRenderPathPoint>& all) {
    for (const auto& p : all) if (p.x < 0.01f && p.y < 0.01f) return true;
    return false;
  };
  CHECK(!sharp(points));
  s.own_radii = 1, s.radii[1] = s.radii[2] = s.radii[3] = 8;
  points.resize(suzu_render_segmented_stroke(&s, nullptr, 0));
  suzu_render_segmented_stroke(&s, points.data(), points.size());
  CHECK(sharp(points));
  CHECK(suzu_render_segmented_stroke(nullptr, nullptr, 0) == 0);
}

}  // namespace

void RunStrokeTests() {
  TestStrokeUniformMatchesRing();
  TestUnevenCorners();
  TestFillStops();
  TestStrokeSingleSide();
  TestStrokeCorners();
  TestStrokeTheme();
  TestStrokeCApi();
}
