#include "suzu/render/c_api.h"
#include "suzu/render/text_style.h"

#include <vector>

#include "test_util.h"

using namespace suzu::render;

namespace {

constexpr int kW = 60, kH = 40;
// 中间一块 20x12 的实心“字”
std::vector<uint8_t> Block() {
  std::vector<uint8_t> t(kW * kH * 4, 0);
  for (int y = 14; y < 26; ++y) {
    for (int x = 20; x < 40; ++x) for (int c = 0; c < 4; ++c) t[(y * kW + x) * 4 + c] = 255;
  }
  return t;
}
struct Out {
  std::vector<uint8_t> back = std::vector<uint8_t>(kW * kH * 4, 0), front = back;
  static const uint8_t* At(const std::vector<uint8_t>& v, int x, int y) { return &v[(y * kW + x) * 4]; }
  bool Front(int x, int y, int r, int g, int b, int a, int near = 3) const {
    const uint8_t* p = At(front, x, y);
    return std::abs(p[2] - r) <= near && std::abs(p[1] - g) <= near && std::abs(p[0] - b) <= near && std::abs(p[3] - a) <= near;
  }
  int Alpha(bool under, int x, int y) const { return At(under ? back : front, x, y)[3]; }
};
Out Paint(const TextStyle& s, const TextImage& image = {}, std::vector<uint8_t> text = Block()) {
  Out o;
  PaintText(text.data(), kW, kH, {{{20, 14, 40, 26}, Rgba{10, 20, 30, 255}}}, s, image, 1.0f, o.back, o.front);
  return o;
}

}  // namespace

void RunTextStyleTests() {
  ColorRamp ramp;
  CHECK(ParseRamp("#FF0000@0,#00FF00@0.5,#0000FF@1", ramp) && ramp.count == 3 && ramp.at[1] == 0.5f && ramp.color[2].b == 255);
  for (const char* bad : {"", "#FF0000@0", "#FF0000@0.6,#00FF00@0.5", "#FF0000@0,#00FF00@1.5", "#FF00@0,#00FF00@1", "#FF0000@0,#00FF00@0.1.2",
                          "#000000@0,#000000@0,#000000@0,#000000@0,#000000@1"}) CHECK(!ParseRamp(bad, ramp) && ramp.count == 0);

  TextStyle s;
  CHECK(!s.Any());
  // 外侧描边只画边，不碰字本身
  s.edge.on = true, s.edge.color = 0xFF0000FF, s.edge.width = 3.0f;
  CHECK(s.Any() && !s.Replaces());
  Out o = Paint(s);
  CHECK(o.Front(18, 20, 255, 0, 0, 255) && o.Alpha(false, 14, 20) == 0);
  // 内侧：外面没有，字的边上是描边色，中间是字色
  s.edge.side = EdgeSide::kInside;
  CHECK(s.Replaces());
  o = Paint(s);
  CHECK(o.Alpha(false, 18, 20) == 0 && o.Front(21, 20, 255, 0, 0, 255) && o.Front(30, 20, 10, 20, 30, 255));
  // 居中：两边都有
  s.edge.side = EdgeSide::kCenter;
  o = Paint(s);
  CHECK(o.Front(19, 20, 255, 0, 0, 255) && o.Front(20, 20, 255, 0, 0, 255) && o.Front(30, 20, 10, 20, 30, 255));

  // 渐变：0 度从左到右，90 度从上到下，径向从中间往外
  s = {};
  CHECK(ParseRamp("#FF0000@0,#0000FF@1", s.fill.ramp));
  s.fill.kind = TextPaint::kLinear, s.fill.angle = 0.0f;
  o = Paint(s);
  CHECK(o.Front(20, 20, 249, 0, 6, 255) && o.Front(39, 20, 6, 0, 249, 255) && o.Front(30, 14, 124, 0, 131, 255, 6));
  s.fill.angle = 90.0f;
  o = Paint(s);
  CHECK(o.Front(20, 14, 244, 0, 11, 255) && o.Front(39, 14, 244, 0, 11, 255) && o.Front(30, 25, 11, 0, 244, 255));
  s.fill.kind = TextPaint::kRadial;
  o = Paint(s);
  CHECK(Out::At(o.front, 30, 20)[2] > 220 && Out::At(o.front, 20, 14)[0] > 240);

  // 图片铺满；读不出来时用字色
  s = {};
  s.fill.kind = TextPaint::kImage;
  const std::vector<uint8_t> green = {0, 200, 0, 255, 0, 200, 0, 255, 0, 200, 0, 255, 0, 200, 0, 255};
  CHECK(Paint(s, {green.data(), 2, 2}).Front(30, 20, 0, 200, 0, 255));
  CHECK(Paint(s).Front(30, 20, 10, 20, 30, 255));
  // 彩色表情保持原色
  std::vector<uint8_t> emoji = Block();
  uint8_t* face = &emoji[(20 * kW + 30) * 4];
  face[0] = 0, face[1] = 180, face[2] = 255;
  CHECK(Paint(s, {green.data(), 2, 2}, emoji).Front(30, 20, 255, 180, 0, 255));

  // 投影在字下面那一层，跟着偏移走
  s = {};
  s.shadow = {true, 0x000000FF, 6.0f, 0.0f, 0.0f};
  o = Paint(s);
  CHECK(!s.Replaces() && o.Alpha(true, 44, 20) == 255 && o.Alpha(true, 22, 20) == 0 && o.Alpha(false, 30, 20) == 0);
  // 内阴影和内发光只在字里
  s = {};
  s.inner_shadow = {true, 0xFF0000FF, 4.0f, 0.0f, 0.0f};
  o = Paint(s);
  CHECK(o.Front(21, 20, 255, 0, 0, 255) && o.Front(35, 20, 10, 20, 30, 255) && o.Alpha(false, 18, 20) == 0);
  s = {};
  s.inner_glow = {true, 0x00FF00FF, 4.0f, 1.0f};
  o = Paint(s);
  CHECK(Out::At(o.front, 20, 20)[1] > Out::At(o.front, 30, 20)[1] + 40 && o.Alpha(false, 18, 20) == 0);
  // 模糊往外散开
  s = {};
  s.blur = 4.0f;
  o = Paint(s);
  CHECK(o.Alpha(false, 18, 20) > 10 && o.Alpha(false, 20, 20) < 200);
  // 几种一起用也不出图边
  s.edge = {true, 0xFFFFFF80, 4.0f, EdgeSide::kCenter, {}, 90.0f};
  s.glow = {true, 0xFF00FFFF, 12.0f, 2.0f};
  s.shadow = {true, 0x000000FF, -20.0f, 20.0f, 20.0f};
  s.inner_glow = {true, 0x00FF00FF, 12.0f, 2.0f};
  o = Paint(s);
  bool sane = true;
  for (const auto* v : {&o.back, &o.front}) for (size_t i = 0; i < v->size(); i += 4) for (int c = 0; c < 3; ++c) sane &= (*v)[i + c] <= (*v)[i + 3] + 1;
  CHECK(sane);

  // C 接口和直接调用画得一样
  SuzuRenderRamp r{};
  CHECK(suzu_render_parse_ramp("#FF0000@0,#0000FF@1", &r) == 1 && r.count == 2 && r.colors[1].b == 255 && r.stops[1] == 1.0f);
  CHECK(suzu_render_parse_ramp("#FF0000", &r) == 0 && r.count == 0 && suzu_render_parse_ramp(nullptr, &r) == 0);
  SuzuRenderTextStyle c{};
  c.struct_size = sizeof(c);
  CHECK(suzu_render_text_style_kind(&c) == 0);
  c.edge_color = {255, 0, 0, 255}, c.edge_width = 3.0f;
  CHECK(suzu_render_text_style_kind(&c) == 1);
  c.fill = 1, c.fill_angle = 0.0f;
  suzu_render_parse_ramp("#FF0000@0,#0000FF@1", &c.fill_ramp);
  CHECK(suzu_render_text_style_kind(&c) == 2);
  s = {};
  s.edge = {true, 0xFF0000FF, 3.0f, EdgeSide::kOutside, {}, 0.0f};
  s.fill.kind = TextPaint::kLinear, s.fill.angle = 0.0f;
  CHECK(ParseRamp("#FF0000@0,#0000FF@1", s.fill.ramp));
  o = Paint(s);
  Out other;
  const std::vector<uint8_t> text = Block();
  const SuzuRenderTextRun run{{20, 14, 40, 26}, {10, 20, 30, 255}};
  CHECK(suzu_render_paint_text(text.data(), kW, kH, &run, 1, &c, nullptr, 0, 0, 1.0f, other.back.data(), other.front.data()) == 1);
  CHECK(other.back == o.back && other.front == o.front);
  CHECK(suzu_render_paint_text(nullptr, kW, kH, &run, 1, &c, nullptr, 0, 0, 1.0f, other.back.data(), other.front.data()) == 0);
}
