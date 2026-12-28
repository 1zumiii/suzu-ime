#include <algorithm>
#include <cmath>
#include <string>

#include "suzu/render/scene_theme.h"
#include "test_util.h"

using namespace suzu::render;

namespace {

const char* const kRig = R"({"version":1,"name":"rig","layout":{"item_gap":14,"item_height":36,"item_padding":10,"column_gap":8,"pager_shift":16},
"pixel":{"cell":1.5,"ramps":{
 "a":{"colors":["#101820","#182028","#202830","#283038","#303840","#384048","#404850","#485058"],"through":true},
 "b":{"colors":["#C07010","#C47818","#C88020","#CC8828","#D09030","#D49838","#D8A040","#DCA848"]}},
 "vessel":{"wall":"a","liquid":"b","cap":"a"},
 "parts":[{"kind":"pipe","ramp":"a","when":"row","points":[["first",-20,0],["first over",-20,-10],["cell:-3:0.5 over",0,-10],["gap:-1 under",0,6]]},
  {"kind":"orb","radius":10,"points":[["first",-20,0]]},
  {"kind":"collar","ramp":"a","each":"joint","points":[["joint",0,0]]},
  {"kind":"sprite","points":[["end",12,-1]],"rows":[".x.","xxx"],"keys":{"x":{"ramp":"b","shade":7,"fire":true}}}]}})";

bool Load(std::string text, SceneTheme& t, std::string& error) {
  return LoadSceneTheme(text, [](const std::string&, std::vector<uint8_t>&) { return false; }, t, error);
}

std::string Swap(std::string s, const std::string& from, const std::string& to) {
  const size_t at = s.find(from);
  CHECK(at != std::string::npos);
  return at == std::string::npos ? s : s.replace(at, from.size(), to);
}

struct Stage {
  SceneTheme theme;
  RenderSession session;
  SceneRenderer renderer;
  SceneFrame frame;
  std::vector<uint8_t> out;
  std::vector<std::string> words{"abcdef", "abcd", "abcde"};
  bool vertical = false;
  std::vector<RectF> cells;

  bool Draw(int selected, double t) {
    CandidateSnapshot snap;
    for (size_t i = 0; i < words.size(); ++i) snap.candidates.push_back({std::to_string(i + 1), words[i], ""});
    snap.highlighted = selected;
    Appearance ap;
    ap.show_preedit = false;
    ap.orientation = vertical ? LayoutOrientation::kVertical : LayoutOrientation::kHorizontal;
    theme.ApplyLayout(ap);
    auto measure = [](std::string_view s, TextRole, float px, int) { return TextMetrics{static_cast<float>(s.size()) * px * 0.5f, px * 1.2f, px * 0.9f}; };
    const DisplayList& list = session.Build(snap, ap, 2.0f, measure);
    cells = list.cells;
    return BuildScene(list, theme, 2.0f, t, frame) && renderer.Render(frame.scene, out);
  }
  // 候选中心略偏上的一格是不是药液
  bool Wet(int i, float down) const {
    const RectF& c = cells[static_cast<size_t>(i)];
    const int x = static_cast<int>((c.left + c.right) * 0.5f) + frame.origin_x, y = static_cast<int>((c.top + c.bottom) * 0.5f + down) + frame.origin_y;
    const uint8_t* p = &out[(static_cast<size_t>(y) * frame.scene.width + x) * 4];
    return p[2] > p[0] + 60;
  }
};

}  // namespace

// 火在两层都会跳：不写 layer 时在后层
void TestFire() {
  // 球里会冒泡，换掉，剩下会动的只有火。火口两行高时没有起伏，加高
  const std::string rig = Swap(Swap(kRig, R"("kind":"orb",)", R"("kind":"collar","ramp":"a",)"), R"(".x.","xxx")", R"(".x.","xxx","xxx","xxx","xxx")");
  for (const bool front : {false, true}) {
    Stage s;
    std::string error;
    CHECK(Load(front ? Swap(rig, R"("kind":"sprite",)", R"("kind":"sprite","layer":"front",)") : rig, s.theme, error));
    CHECK(s.Draw(-1, 10.0));
    const std::vector<uint8_t> before = s.out;
    CHECK(s.Draw(-1, 10.25) && s.out != before);
  }
}

// 药液的动法读主题：不写和写成默认值一样，写慢了途中就更低，晃动可以关掉
void TestPour() {
  std::string error;
  auto shot = [&](const std::string& pour, double after) {
    Stage s;
    CHECK(Load(pour.empty() ? kRig : Swap(kRig, "\"parts\":", "\"pour\":" + pour + ",\"parts\":"), s.theme, error));
    CHECK(s.Draw(0, 10.0) && s.Draw(2, 10.02) && s.Draw(2, 10.02 + after) && s.Draw(2, 10.02 + after * 2));
    return s.out;
  };
  const std::string same = R"({"rise":0.3,"flow":0.27,"drain":0.3,"linger":1.2,"stir":1,"calm":1.3})";
  CHECK(shot("", 0.1) == shot(same, 0.1));
  for (const char* p : {R"({"rise":3})", R"({"flow":3})", R"({"linger":0.05})", R"({"stir":0})"}) CHECK(shot("", 0.1) != shot(p, 0.1));
  SceneTheme t;
  CHECK(!Load(Swap(kRig, "\"parts\":", "\"pour\":{\"rise\":0},\"parts\":"), t, error));
  CHECK(!Load(Swap(kRig, "\"parts\":", "\"pour\":{\"speed\":1},\"parts\":"), t, error));
}

void RunPixelTests() {
  TestFire();
  TestPour();
  std::string error;
  Stage s;
  CHECK(Load(kRig, s.theme, error));
  CHECK(s.theme.Animated() && s.theme.pixel != nullptr && !s.theme.panel.enabled);

  // 第一次出现就是满的，上方留着空
  CHECK(s.Draw(0, 10.0));
  CHECK(s.Wet(0, -10) && !s.Wet(1, -10) && !s.Wet(2, -10) && !s.Wet(0, -31));
  // 换选当帧就淹过文字，旧的退到文字以下；连着换也一样
  double t = 10.0;
  for (const int to : {1, 2, 0, 2, 1}) {
    t += 0.03;
    CHECK(s.Draw(to, t));
    for (int i = 0; i < 3; ++i) {
      CHECK(s.Wet(i, -10) == (i == to));
      CHECK(i == to || !s.Wet(i, 12));
    }
  }
  // 静下来后液面只有高低两档，每一段都够宽，不会零星缺口
  {
    double u = t;
    for (int i = 0; i < 90; ++i) CHECK(s.Draw(1, u += 0.033));
    const RectF& c = s.cells[1];
    const int cell = s.frame.scene.pixel->cell, ox = s.frame.origin_x, oy = s.frame.origin_y;
    std::vector<int> tops;
    for (int x = static_cast<int>(c.left) + 6 * cell; x < static_cast<int>(c.right) - 6 * cell; x += cell) {
      int y = static_cast<int>(c.top) + 4 * cell;
      while (y < static_cast<int>(c.bottom) && s.out[(static_cast<size_t>(y + oy) * s.frame.scene.width + x + ox) * 4 + 2] <= s.out[(static_cast<size_t>(y + oy) * s.frame.scene.width + x + ox) * 4] + 60) ++y;
      tops.push_back(y);
    }
    int steps = 0;
    for (size_t i = 1; i < tops.size(); ++i) steps += tops[i] != tops[i - 1];
    CHECK(!tops.empty() && steps <= static_cast<int>(tops.size()) / 20 + 1);
    CHECK(*std::max_element(tops.begin(), tops.end()) - *std::min_element(tops.begin(), tops.end()) <= cell);
    CHECK(s.Draw(2, u + 0.03) && s.Draw(1, u + 0.06));
    t = u + 0.06;
  }
  // 旧的留一点残液，过一会儿排空
  CHECK(s.Wet(2, 27));
  for (int i = 0; i < 60; ++i) CHECK(s.Draw(1, t += 0.033));
  CHECK(s.Wet(1, -10) && !s.Wet(2, 27) && !s.Wet(0, 27));
  // 时间不走（静止画面）时直接到位
  CHECK(s.Draw(0, t) && s.Wet(0, -10) && !s.Wet(1, 27));

  // 交来文字后：泡在药液里的取 wet，露在外面的取 dry，灌的过程中同一个候选两种都有
  {
    PixelInk ink;
    ink.width = 2000, ink.height = 200, ink.stride = ink.width * 4;
    for (size_t i = 0; i < static_cast<size_t>(ink.width) * ink.height; ++i) {
      ink.dry.insert(ink.dry.end(), {255, 0, 255, 255});
      ink.wet.insert(ink.wet.end(), {0, 255, 0, 255});
    }
    s.renderer.SetInk(ink);
    auto count = [&](int i, uint8_t green) {
      const RectF& c = s.cells[static_cast<size_t>(i)];
      const int x = static_cast<int>((c.left + c.right) * 0.5f) + s.frame.origin_x;
      int n = 0;
      for (int y = static_cast<int>(c.top) + 8; y < static_cast<int>(c.bottom) - 8; ++y) n += s.out[(static_cast<size_t>(y + s.frame.origin_y) * s.frame.scene.width + x) * 4 + 1] == green;
      return n;
    };
    CHECK(s.Draw(0, t) && count(0, 255) > 40 && count(1, 255) == 0);
    CHECK(s.Draw(1, t + 0.03) && count(1, 255) > 15 && count(1, 0) > 15 && count(0, 255) > 15);
    for (int i = 0; i < 40; ++i) CHECK(s.Draw(1, t + 0.06 + i * 0.033));
    CHECK(count(1, 255) > 40 && count(0, 255) == 0);
    s.renderer.SetInk({});
    t += 2.0;
    CHECK(s.Draw(0, t) && s.Draw(0, t));
  }

  // 不能压住光标的范围包住伸出去的部件，但不含光晕
  const RectF solid = s.frame.scene.pixel->solid;
  CHECK(solid.left < s.cells[0].left - 40 && solid.top < s.cells[0].top - 20 && solid.bottom > s.cells[0].bottom);
  CHECK(solid.left >= static_cast<float>(-s.frame.origin_x) && solid.bottom <= static_cast<float>(s.frame.scene.height - s.frame.origin_y));

  // 画布大小不随时间和选中变化
  const int w = s.frame.scene.width, h = s.frame.scene.height;
  CHECK(s.Draw(2, t + 1.0) && s.frame.scene.width == w && s.frame.scene.height == h);

  // 一个候选、竖排都画得出来；找不到的位置只是不画那个部件
  s.words = {"a"};
  CHECK(s.Draw(0, t + 2.0) && s.Wet(0, -10));
  s.words = {"abc", "abcdefgh", "ab", "abcd"};
  s.vertical = true;
  CHECK(s.Draw(3, t + 3.0) && s.Wet(3, -10) && !s.Wet(0, -10));

  // 提示框：单独一节灌满的
  RenderSession notice;
  CHECK(BuildScene(notice.BuildNotice(120, 80, 10, true), s.theme, 2.0f, 0, s.frame) && s.frame.scene.pixel != nullptr);
  CHECK(s.frame.scene.pixel->tubes.size() == 1 && s.frame.scene.pixel->tubes[0].selected);

  // 间距只会放大，不会缩小用户设的
  Appearance wide;
  wide.item_gap = 40.0f, wide.item_height = 60.0f;
  s.theme.ApplyLayout(wide);
  CHECK(wide.item_gap == 40.0f && wide.item_height == 60.0f && wide.item_padding_x == 20.0f);
  Appearance plain, same;
  SceneTheme{}.ApplyLayout(plain);
  CHECK(plain.item_gap == same.item_gap && plain.line_gap == same.line_gap && plain.pager_offset_x == same.pager_offset_x);

  // 调速、调光不影响原主题
  SceneTheme still = s.theme;
  SceneAdjust a;
  a.speed = 0.0f;
  still.Adjust(a);
  CHECK(!still.Animated() && s.theme.Animated());

  SceneTheme bad;
  for (const auto& [from, to] : std::initializer_list<std::pair<const char*, const char*>>{
           {"\"cell\":1.5", "\"cell\":0"}, {"\"wall\":\"a\"", "\"wall\":\"z\""}, {"cell:-3:0.5", "cell:-3:7"}, {"\"first\",-20,0", "\"nowhere\",-20,0"},
           {"[\"joint\",0,0]", "[\"gap:x\",0,0]"}, {"\"each\":\"joint\",", ""}, {"\".x.\"", "\".y.\""}, {"\".x.\"", "\".x\""}, {"\"kind\":\"orb\"", "\"kind\":\"cube\""},
           {"\"#485058\"", "\"red\""}, {"\"item_gap\":14", "\"item_gap\":-1"}, {"\"through\":true", "\"sharp\":3"}}) {
    CHECK(!Load(Swap(kRig, from, to), bad, error) && !error.empty());
  }
}
