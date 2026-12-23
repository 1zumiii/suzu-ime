#include "suzu/render/stroke.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "suzu/render/c_api.h"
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
  CHECK(suzu_render_segmented_stroke(nullptr, nullptr, 0) == 0);
}

}  // namespace

void RunStrokeTests() {
  TestStrokeUniformMatchesRing();
  TestStrokeSingleSide();
  TestStrokeCorners();
  TestStrokeTheme();
  TestStrokeCApi();
}
