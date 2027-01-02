// 部件的通用属性：挂载、伸缩、状态、触发、路线、贴图、表面花样和像素化
#include <algorithm>
#include <cmath>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "../src/scene_internal.h"
#include "suzu/render/scene_clearance.h"
#include "suzu/render/scene_states.h"
#include "suzu/render/scene_theme.h"

namespace {

using namespace suzu::render;

int g_failed_parts = 0;
void Check(bool ok, const char* expr, int line) {
  if (ok) return;
  std::cerr << "FAIL scene_parts_tests.cpp:" << line << ": " << expr << "\n";
  ++g_failed_parts;
}
#define CHECK(expr) Check((expr), #expr, __LINE__)
bool Near(float a, float b, float by = 0.6f) { return std::fabs(a - b) <= by; }

const DisplayList& Lay(RenderSession& session, int count, int selected, int page = 0, bool vertical = false, const char* text = "你好") {
  static const TextMeasurer measure = [](std::string_view s, TextRole, float px, int) { return TextMetrics{static_cast<float>(s.size()) / 3.0f * px, px * 1.25f, px * 0.9f}; };
  CandidateSnapshot snap;
  snap.preedit = "ni";
  for (int i = 0; i < count; ++i) {
    CandidateItem c;
    c.text = i == 1 ? std::string(text) + "今天晚上" : text;
    c.label = std::to_string(i + 1);
    snap.candidates.push_back(c);
  }
  snap.highlighted = selected, snap.page_no = page, snap.is_last_page = false;
  Appearance ap;
  ap.show_preedit = true;
  ap.orientation = vertical ? LayoutOrientation::kVertical : LayoutOrientation::kHorizontal;
  RenderPipelineConfig pipe;
  pipe.render_template.kind = RenderTemplateKind::kCardGrid;
  return session.Build(snap, ap, 2.0f, measure, &pipe);
}

const char* kHead = R"({"version":1,"name":"t","materials":{"p":{"base":"#303040"},"s":{"base":"#905090"}},"slots":{"panel":{"material":"p"},"selected":{"material":"s"%SURFACE%}},"ambient":{"intensity":1})";
bool Load(const std::string& rest, SceneTheme& t, std::string& error, const std::string& surface = "") {
  std::string json = kHead;
  json.replace(json.find("%SURFACE%"), 9, surface);
  return LoadSceneTheme(json + (rest.empty() ? "" : "," + rest) + "}", nullptr, t, error);
}
std::string Dot(const std::string& extra) { return R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["aa","aa"],"unit":1)" + extra + "}]"; }

// 宽 2 高 1 的板，中间一段是 [-0.2, 0.2]
Mesh Plate() {
  Mesh m;
  const float xs[] = {-0.8f, -0.2f, 0.2f, 0.8f};
  for (int i = 0; i < 3; ++i) {
    const uint32_t at = static_cast<uint32_t>(m.positions.size());
    for (const Vec3& v : {Vec3{xs[i], -0.4f, 0}, Vec3{xs[i + 1], -0.4f, 0}, Vec3{xs[i + 1], 0.4f, 0}, Vec3{xs[i], 0.4f, 0}}) m.positions.push_back(v);
    for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(at + k);
  }
  m.parts.push_back(Mesh::Part{0, static_cast<uint32_t>(m.indices.size()), {}});
  m.surface = 1.28f;
  return m;
}

void TestStretch() {
  const Mesh plate = Plate();
  SceneStretch how;
  how.x = true, how.cut_x = {0.375f, 0.625f};
  float w = 0, h = 0;
  const auto wide = StretchMesh(plate, how, 2.0f, 0.4f);
  MeshHalf(*wide, w, h);
  CHECK(Near(w, 2.0f, 1e-3f) && Near(h, 0.4f, 1e-3f));
  // 两头还是 0.6 宽
  std::set<int> edges;
  for (const Vec3& v : wide->positions) edges.insert(static_cast<int>(std::lround(v.x * 100)));
  CHECK(edges == (std::set<int>{-200, -140, 140, 200}));
  // 比两头加起来还窄：整个缩，不会翻过来
  const auto thin = StretchMesh(plate, how, 0.3f, 0.4f);
  MeshHalf(*thin, w, h);
  CHECK(Near(w, 0.3f, 1e-3f));
  how.repeat = true;
  const auto tiled = StretchMesh(plate, how, 2.0f, 0.4f);
  MeshHalf(*tiled, w, h);
  CHECK(Near(w, 2.0f, 1e-3f) && tiled->indices.size() == (2 + 7) * 6);  // 2.8 长放 7 份 0.4
}

void TestAnchors() {
  SceneTheme t;
  std::string e;
  RenderSession session;
  SceneFrame f;
  CHECK(Load(Dot(R"(,"anchor":"item","position":[0,0],"selected":{"move":[0,-5],"scale":2})"), t, e));
  const DisplayList& list = Lay(session, 4, 2);
  CHECK(list.cells.size() == 4 && !list.vertical && list.selected == 2);
  CHECK(BuildScene(list, t, 2.0f, 0.0, f) && f.scene.sprites.size() == 4);
  if (f.scene.sprites.size() == 4) {
    for (size_t i = 0; i < 4; ++i) CHECK(Near(f.scene.sprites[i].x, list.cells[i].left + f.origin_x));
    CHECK(Near(f.scene.sprites[2].y, f.scene.sprites[1].y - 10.0f) && Near(f.scene.sprites[2].half_w, 4.0f) && Near(f.scene.sprites[1].half_w, 2.0f));
  }
  CHECK(Load(Dot(R"(,"anchor":"pager")"), t, e) && BuildScene(list, t, 2.0f, 0.0, f) && f.scene.sprites.size() == 1);
  CHECK(Load(Dot(R"(,"anchor":"header")"), t, e) && BuildScene(list, t, 2.0f, 0.0, f) && f.scene.sprites.size() == 1);
  CHECK(Load(Dot(R"(,"when":"vertical")"), t, e) && BuildScene(list, t, 2.0f, 0.0, f) && f.scene.sprites.empty());
  CHECK(BuildScene(Lay(session, 4, 0, 0, true), t, 2.0f, 0.0, f) && f.scene.sprites.size() == 1);
  // 提示框没有候选
  CHECK(Load(Dot(R"(,"anchor":"item")"), t, e) && BuildScene(session.BuildNotice(120, 60, 8, false), t, 2.0f, 0.0, f) && f.scene.sprites.empty());
}

void TestReactions() {
  SceneTheme t;
  std::string e;
  RenderSession session;
  SceneMotionState state;
  SceneFrame f;
  CHECK(Load(Dot(R"(,"on":{"select":{"move":[10,0],"rise":0.1,"fall":0.2,"directional":true},"page":{"scale":2,"rise":0.1,"fall":0.2},"appear":{"opacity":0,"fall":0.2}})"), t, e));
  CHECK(!t.Animated() && Near(t.ReactTail(), 0.3f, 1e-3f));
  const auto at = [&](double now, int selected, int page = 0, const char* text = "你好", bool reduced = false) {
    CHECK(BuildSceneWithMotion(Lay(session, 4, selected, page, false, text), t, 2.0f, now, state, reduced, f));
    return f.scene.sprites.empty() ? SceneSprite{} : f.scene.sprites[0];
  };
  CHECK(at(1.0, 0).art == nullptr && f.settling);               // 出现：从看不见开始
  CHECK(at(1.1, 0).opacity > 0.3f && f.settling);
  const float rest = at(2.0, 0).x;
  CHECK(!f.settling && f.scene.sprites[0].opacity == 1.0f);     // 演完就停
  CHECK(at(3.0, 1).x == rest && f.settling);
  CHECK(Near(at(3.1, 1).x, rest + 20.0f));                      // 往后换选
  CHECK(Near(at(4.0, 1).x, rest) && !f.settling);
  at(5.0, 0);
  CHECK(Near(at(5.1, 0).x, rest - 20.0f));                      // 往回换选方向相反
  at(6.0, 0);
  const int width = f.scene.width;
  at(7.0, 0, 1, "天气");
  CHECK(Near(at(7.1, 0, 1, "天气").half_w, 4.0f) && f.settling && f.scene.width == width);
  at(8.0, 0, 1, "天气");
  at(9.0, 0, 1, "大家");                                        // 只是接着打字，不算翻页
  CHECK(!f.settling);
  at(10.0, 1, 1, "大家", true);
  CHECK(!f.settling && Near(at(10.1, 1, 1, "大家", true).x, rest));  // 减弱动态效果
  state.Reset();
  CHECK(at(11.0, 0).art == nullptr);

  // 平时与选中之间慢慢过渡，跟随的部件走过去
  CHECK(Load(Dot(R"(,"anchor":"item","position":[0,0],"selected":{"scale":3},"ease":0.2)"), t, e));
  SceneMotionState eased;
  CHECK(BuildSceneWithMotion(Lay(session, 4, 0), t, 2.0f, 1.0, eased, false, f) && Near(f.scene.sprites[0].half_w, 6.0f));
  CHECK(BuildSceneWithMotion(Lay(session, 4, 1), t, 2.0f, 2.0, eased, false, f));
  CHECK(BuildSceneWithMotion(Lay(session, 4, 1), t, 2.0f, 2.1, eased, false, f) && Near(f.scene.sprites[0].half_w, 4.0f) && Near(f.scene.sprites[1].half_w, 4.0f));
  CHECK(BuildSceneWithMotion(Lay(session, 4, 1), t, 2.0f, 2.3, eased, false, f) && Near(f.scene.sprites[0].half_w, 2.0f) && Near(f.scene.sprites[1].half_w, 6.0f) && !f.settling);
  CHECK(Load(Dot(R"(,"anchor":"selected","position":[0,0],"follow":0.2)"), t, e));
  SceneMotionState walk;
  CHECK(BuildSceneWithMotion(Lay(session, 4, 0), t, 2.0f, 1.0, walk, false, f));
  const float from = f.scene.sprites[0].x;
  const float to = from + session.CurrentList().cells[3].left - session.CurrentList().cells[0].left;
  CHECK(BuildSceneWithMotion(Lay(session, 4, 3), t, 2.0f, 2.0, walk, false, f) && Near(f.scene.sprites[0].x, from) && f.settling);
  CHECK(BuildSceneWithMotion(Lay(session, 4, 3), t, 2.0f, 2.05, walk, false, f) && f.scene.sprites[0].x > from + 5.0f && f.scene.sprites[0].x < to - 5.0f);
  CHECK(BuildSceneWithMotion(Lay(session, 4, 3), t, 2.0f, 2.3, walk, false, f) && Near(f.scene.sprites[0].x, to, 1.5f) && !f.settling);
}

// 一根竖着的方条：压扁、弯曲、近大远小各量一次
void TestDeform() {
  Mesh bar;
  for (const float y : {-1.0f, 1.0f}) for (const float x : {-0.1f, 0.1f}) for (const float z : {-0.1f, 0.1f}) bar.positions.push_back(Vec3{x, y, z}), bar.normals.push_back(Vec3{1.0f, 0.0f, 0.0f});
  std::vector<Vec3> p, n;
  SceneModel m{};
  CHECK(!Deformed(m));
  PoseVertices(bar, m, p, n);
  CHECK(p[7].x == 0.1f && p[7].y == 1.0f && p[7].z == 0.1f);
  m.squash = Vec3{2.0f, 0.5f, 1.0f};
  CHECK(Deformed(m));
  PoseVertices(bar, m, p, n);
  CHECK(Near(p[7].x, 0.2f, 1e-4f) && Near(p[7].y, 0.5f, 1e-4f) && Near(p[0].y, -0.5f, 1e-4f));
  // 向右弯 90 度：总长不变，顶端朝右，底边不动
  m = SceneModel{}, m.bend_z = 1.5707963f;
  PoseVertices(bar, m, p, n);
  const float r = 2.0f / 1.5707963f;
  CHECK(Near((p[4].x + p[6].x) * 0.5f, r, 1e-3f) && Near((p[4].y + p[6].y) * 0.5f, r - 1.0f, 1e-3f) && Near(p[0].x, -0.1f, 1e-4f) && Near(p[0].y, -1.0f, 1e-4f));
  CHECK(Near(n[6].x, 0.0f, 1e-3f) && Near(n[6].y, -1.0f, 1e-3f) && Near(n[0].x, 1.0f, 1e-3f));
  // 往前弯时顶端朝人
  m = SceneModel{}, m.bend_x = 0.8f;
  PoseVertices(bar, m, p, n);
  CHECK(p[4].z > 0.5f && p[4].y < 1.0f && Near(p[4].x, -0.1f, 1e-4f));
  m = SceneModel{}, m.perspective = 1.0f;
  PoseVertices(bar, m, p, n);
  CHECK(p[7].x > 0.1f && p[6].x < 0.1f);

  SceneTheme t;
  std::string e;
  CHECK(!Load(Dot(R"(,"selected":{"squash":[1,0,1]})"), t, e) && !Load(Dot(R"(,"perspective":0.5)"), t, e));
  CHECK(Load(Dot(R"(,"on":{"select":{"squash":[1.5,0.5,1],"bend":[0,30]}})"), t, e));
}

void TestRouteAndFrames() {
  SceneTheme t;
  std::string e;
  RenderSession session;
  SceneFrame f;
  CHECK(Load(R"("sprites":[{"palette":{"a":"#FF0000"},"frames":[["a."],[".a"]],"fps":2,"route":{"along":"top","period":4,"flip":true}}])", t, e) && t.Animated());
  const DisplayList& list = Lay(session, 3, 0);
  const auto at = [&](double now) { return BuildScene(list, t, 2.0f, now, f), f.scene.sprites[0]; };
  const float left = static_cast<float>(list.panel_x + at(0).x * 0 + f.origin_x), right = left + static_cast<float>(list.panel_w);
  CHECK(Near(at(0).x, left, 1.5f) && at(0).frame == 0 && !at(0).flip);
  CHECK(Near(at(1).x, (left + right) * 0.5f, 1.5f) && at(0.6).frame == 1);
  CHECK(Near(at(2).x, right, 1.5f) && at(3).flip && Near(at(3).x, (left + right) * 0.5f, 1.5f));
  const int width = f.scene.width;
  at(0);
  CHECK(f.scene.width == width);
  t.Adjust(SceneAdjust{1.0f, 1.0f, 0.0f});
  CHECK(!t.Animated());
}

void TestPixels() {
  SceneTheme t;
  std::string e;
  RenderSession session;
  SceneFrame f;
  std::vector<uint8_t> out;
  SceneRenderer r;
  // 贴图的颜色原样画出来，透明的地方不动
  CHECK(Load(R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a.a"],"unit":4,"position":[0.5,0.5]}])", t, e));
  const DisplayList& list = Lay(session, 3, 0);
  CHECK(BuildScene(list, t, 2.0f, 0.0, f) && r.Render(f.scene, out));
  const SceneSprite p = f.scene.sprites[0];
  const auto px = [&](float x, float y) { return &out[(static_cast<size_t>(y) * static_cast<size_t>(f.scene.width) + static_cast<size_t>(x)) * 4]; };
  CHECK(px(p.x - 8, p.y)[2] == 255 && px(p.x - 8, p.y)[1] == 0 && px(p.x, p.y)[2] < 100 && px(p.x + 8, p.y)[2] == 255);
  // 像素化：每一格里颜色相同
  CHECK(Load(R"("pixelate":{"cell":2,"levels":6})", t, e) && BuildScene(list, t, 2.0f, 0.0, f) && r.Render(f.scene, out));
  bool even = f.scene.pixelate.cell == 4 && f.origin_x % 4 == 0 && f.origin_y % 4 == 0;
  for (int y = 0; even && y < f.scene.height; ++y) {
    for (int x = 0; even && x < f.scene.width; ++x) even = std::equal(px(static_cast<float>(x), static_cast<float>(y)), px(static_cast<float>(x), static_cast<float>(y)) + 4, px(static_cast<float>(x / 4 * 4), static_cast<float>(y / 4 * 4)));
  }
  CHECK(even && t.pixel_text == 0.0f);
  CHECK(Load(R"("pixelate":{"text":16})", t, e) && t.pixel_text == 16.0f);
  CHECK(Load(R"("pixelate":{"text":1.5})", t, e) && t.pixel_text == 12.0f);
  // 花样只落在自己的形状里，也不改透明度
  std::vector<uint8_t> plain;
  CHECK(Load("", t, e) && BuildScene(list, t, 2.0f, 0.0, f) && r.Render(f.scene, plain));
  CHECK(Load("", t, e, R"(,"surface":{"lines":{"spacing":4,"width":2,"strength":1},"noise":{"strength":0.3,"rate":10},"sweep":{"period":2}})") && t.Animated());
  CHECK(BuildScene(list, t, 2.0f, 0.5, f) && r.Render(f.scene, out) && out.size() == plain.size());
  const RectF on = f.scene.elements.back().rect;
  size_t inside = 0, outside = 0, alpha = 0;
  for (size_t i = 0; i < out.size(); i += 4) {
    const float x = static_cast<float>(i / 4 % static_cast<size_t>(f.scene.width)), y = static_cast<float>(i / 4 / static_cast<size_t>(f.scene.width));
    const bool changed = !std::equal(&out[i], &out[i] + 3, &plain[i]);
    (x + 1 >= on.left && x <= on.right && y + 1 >= on.top && y <= on.bottom ? inside : outside) += changed;
    alpha += out[i + 3] != plain[i + 3];
  }
  CHECK(inside > 1000 && outside == 0 && alpha == 0);
}

// 待机、瞌睡、惊醒、跳
const char* kCat = R"("sprites":[{"name":"cat","palette":{"a":"#FF0000"},"frames":[["a."],[".a"],["aa"],["a."],[".a"]],"unit":1,"fps":10,
  "states":[{"name":"idle","frames":[0,1]},{"name":"nap","frames":[2],"move":[0,10],"ease":0.4},{"name":"wake","frames":[3],"ease":0},{"name":"jump","frames":[4,3,4],"loop":false,"move":[0,-20],"ease":0}],
  "next":[{"from":"nap","on":"type","to":"wake"},{"from":"wake","after":0.5,"to":"idle"},{"from":"idle","after":3,"to":"nap"},{"on":"select","to":"jump"},{"from":"jump","on":"end","to":"idle"}]}])";

void TestStates() {
  SceneTheme t;
  std::string error;
  CHECK(Load(kCat, t, error));
  CHECK(t.sprites.size() == 1 && t.sprites[0].props.states.size() == 4 && t.sprites[0].props.machine == 0);
  CHECK(t.HasStates() && t.Animated());
  RenderSession session;
  SceneMotionState motion;
  SceneFrame f;
  double now = 0.0;
  const auto draw = [&](double at, int selected = 0, const char* text = "你好", bool reduced = false) {
    now = at;
    CHECK(BuildSceneWithMotion(Lay(session, 3, selected, 0, false, text), t, 2.0f, at, motion, reduced, f));
    return f.scene.sprites.empty() ? SceneSprite{} : f.scene.sprites[0];
  };
  const auto run = [&](double to, int selected = 0, const char* text = "你好") {
    SceneSprite o{};
    for (double at = now + 0.1; at < to - 0.05; at += 0.1) o = draw(at, selected, text);
    return draw(to, selected, text);
  };
  const auto state = [&] { return motion.reactions.States()->At(t.sprites[0].props, 0); };

  const float rest = draw(10.0).y;
  CHECK(state() == 0);
  CHECK(draw(10.05).frame == 0 && draw(10.15).frame == 1 && draw(10.25).frame == 0);
  run(12.9);
  CHECK(state() == 0);
  run(13.1);
  CHECK(state() == 1);
  // 慢慢趴下去
  const float mid = draw(13.2).y;
  CHECK(mid > rest + 1.0f && mid < rest + 19.0f);
  CHECK(Near(run(14.0).y, rest + 20.0f) && f.scene.sprites[0].frame == 2);
  // 睡着时换选走后面那条，打字才惊醒
  CHECK(draw(14.1, 0, "再见").frame == 3 && state() == 2);
  CHECK(Near(f.scene.sprites[0].y, rest));
  run(14.7, 0, "再见");
  CHECK(state() == 0);
  // 醒着时打字没有对应的切换
  draw(14.8, 0, "你好");
  CHECK(state() == 0);
  // 换选跳一下，放完停不住，回到待机
  CHECK(draw(14.9, 1).frame == 4 && state() == 3);
  CHECK(draw(15.05, 1).frame == 3 && draw(15.15, 1).frame == 4);
  CHECK(Near(f.scene.sprites[0].y, rest - 40.0f));
  draw(15.25, 1);
  CHECK(state() == 0);
  // 半路再换选，从头跳起
  draw(15.3, 2), draw(15.5, 2), draw(15.55, 1);
  CHECK(state() == 3 && f.scene.sprites[0].frame == 4);
  // 停画很久不算在“过几秒”里，放完的照样放完
  draw(100.0, 1);
  CHECK(state() == 0);
  run(102.8, 1);
  CHECK(state() == 0);
  run(103.2, 1);
  CHECK(state() == 1);
  // 收起再弹出，从头来过
  motion.Reset(), draw(200.0);
  CHECK(state() == 0);

  // 收起不久又弹出：状态接着走，收起的时间也算
  const auto reopen = [&](double left, double back) {
    motion.Reset(), draw(left), motion.Suspend(), motion.Suspend();
    return draw(back, 0, "再见");
  };
  reopen(300.0, 300.3);
  CHECK(state() == 0);
  reopen(300.0, 310.0);      // 收起时睡着了，弹出就惊醒
  CHECK(state() == 2);
  CHECK(Near(f.scene.sprites[0].y, rest + 20.0f) || f.scene.sprites[0].frame == 3);
  reopen(300.0, 300.0 + kSceneKeep + 1.0);
  CHECK(state() == 0);       // 隔久了从头来过
  draw(299.0);
  CHECK(state() == 0);
  // 静止的画面只画过一帧，看了 40 秒才收起，从收起时算起
  const auto stare = [&](double back) { motion.Reset(), draw(300.0), motion.Suspend(340.0), motion.Suspend(360.0), draw(back, 0, "再见"); };
  stare(345.0);
  CHECK(state() == 2);
  stare(341.0 + kSceneKeep);
  CHECK(state() == 0);
  // 一直在打字就不会睡着，停下来满 3 秒才睡。中间收起再弹出也一样
  motion.Reset(), draw(400.0);
  for (int i = 1; i <= 12; ++i) {
    draw(400.0 + i, 0, i % 2 != 0 ? "再见" : "你好");
    if (i % 3 == 0) motion.Suspend();
    CHECK(state() == 0);
  }
  run(414.8);
  CHECK(state() == 0);
  run(415.2);
  CHECK(state() == 1);
  // 看了快 3 秒候选才上屏，接着打下一个词，不会刚睡就惊醒
  motion.Reset(), draw(500.0), run(502.9), motion.Suspend(), draw(503.2, 0, "再见");
  CHECK(state() == 0);
  motion.Reset(), draw(200.0);

  // 编辑时停在某个状态，重置之后还停着，放开就接着走
  motion.reactions.Hold(1, 0, 1);
  CHECK(Near(draw(200.1).y, rest + 20.0f) && f.scene.sprites[0].frame == 2);
  motion.Reset();
  CHECK(Near(draw(200.2).y, rest + 20.0f));
  motion.reactions.Hold(1, 0, -1);
  CHECK(Near(draw(200.3).y, rest));

  // 减少动态效果时不离开起始状态
  SceneMotionState calm;
  for (const int selected : {0, 1, 1}) CHECK(BuildSceneWithMotion(Lay(session, 3, selected), t, 2.0f, 0.0, calm, true, f) && Near(f.scene.sprites[0].y, rest));
  // 没有画布时画起始状态
  CHECK(BuildScene(Lay(session, 3, 0), t, 2.0f, 0.15, f) && f.scene.sprites[0].frame == 1 && Near(f.scene.sprites[0].y, rest));

  // 编辑时试看
  SceneMotionState tried;
  CHECK(BuildSceneWithMotion(Lay(session, 3, 0), t, 2.0f, 1.0, tried, false, f));
  tried.reactions.Play(SceneEvent::kSelect);
  CHECK(BuildSceneWithMotion(Lay(session, 3, 0), t, 2.0f, 1.1, tried, false, f) && tried.reactions.States()->At(t.sprites[0].props, 0) == 3);
}

// 灯光和光环也有动作、跟随和状态
void TestLightAndRingProps() {
  SceneTheme t;
  std::string error;
  RenderSession session;
  SceneFrame f;
  const char* next = R"("next":[{"from":"off","on":"type","to":"on"}])";
  CHECK(Load(std::string(R"("lights":[{"position":[0.5,0,60],"size":[40,0],"color":"#FFFFFF","states":[{"name":"off"},{"name":"on","bright":3,"scale":2,"move":[5,0],"ease":0}],)") + next +
             R"(}],"rings":[{"size":[0.6,0.6],"color":"#FFFFFF","opacity":[0.5,0.5],"states":[{"name":"off"},{"name":"on","tint":"#FF0000","bright":2,"turn":[0,0,90],"scale":1.5,"ease":0}],)" + next + "}]", t, error));
  CHECK(t.HasStates() && t.rings[0].props.machine == 0 && t.lights[0].props.machine == 1 && !t.Animated());
  SceneMotionState motion;
  const auto draw = [&](double at, const char* text) { CHECK(BuildSceneWithMotion(Lay(session, 3, 0, 0, false, text), t, 2.0f, at, motion, false, f)); };
  draw(1.0, "你好");
  const SceneLight l = f.scene.lights[0];
  const SceneRing r = f.scene.rings[0];
  const int w = f.scene.width, h = f.scene.height, ox = f.origin_x;
  draw(1.2, "再见"), draw(1.4, "再见");
  CHECK(Near(f.scene.lights[0].color.r, l.color.r * 3.0f, 1e-3f) && Near(f.scene.lights[0].half_w, l.half_w * 2.0f) && Near(f.scene.lights[0].position.x, l.position.x + 10.0f));
  CHECK(f.scene.rings[0].color.g == 0 && Near(f.scene.rings[0].front, 1.0f, 1e-3f) && Near(f.scene.rings[0].rx, r.rx * 1.5f) && Near(f.scene.rings[0].tilt, 1.5708f, 1e-3f));
  // 变大变亮时画布不跟着变
  CHECK(f.scene.width == w && f.scene.height == h && f.origin_x == ox);
  // 试看时停在某个状态
  motion.reactions.Hold(4, 0, 0), draw(1.5, "再见");
  CHECK(Near(f.scene.lights[0].half_w, l.half_w) && Near(f.scene.rings[0].rx, r.rx * 1.5f));
  // 熄灭的灯还占着位置，不会改按天光算
  CHECK(Load(R"("lights":[{"position":[0.5,0,60],"color":"#FFFFFF","states":[{"name":"a","opacity":0}]}])", t, error));
  CHECK(BuildScene(Lay(session, 3, 0), t, 2.0f, 0.0, f) && f.scene.lights.size() == 1 && f.scene.lights[0].color.r == 0.0f);
  // 光环每个候选一圈，灯不行
  CHECK(Load(R"("rings":[{"size":[0.6,0.6],"anchor":"item","color":"#FFFFFF","selected":{"scale":2}}])", t, error));
  CHECK(BuildScene(Lay(session, 3, 1), t, 2.0f, 0.0, f) && f.scene.rings.size() == 3 && Near(f.scene.rings[0].ry * 2.0f, f.scene.rings[1].ry));
  CHECK(!Load(R"("lights":[{"anchor":"item","position":[0.5,0,60],"color":"#FFFFFF"}])", t, error));
  CHECK(!Load(R"("rings":[{"size":[0.6,0.6],"color":"#FFFFFF","route":{"along":"top"}}])", t, error));
}

// 选中框滑动时跟随的部件自己走自己的，从旧的那格走到新的那格
void TestFollowWhileSliding() {
  SceneTheme t;
  std::string error;
  CHECK(Load(Dot(R"(,"anchor":"selected","position":[0.5,0.5],"follow":0.4)") + R"(,"transitions":{"select":{"style":"slide","duration":0.4}})", t, error));
  RenderSession session;
  SceneMotionState motion;
  SceneFrame f;
  const auto draw = [&](double at, int selected) {
    CHECK(BuildSceneWithMotion(Lay(session, 3, selected), t, 2.0f, at, motion, false, f));
    CHECK(f.selected >= 0);
    return f.scene.sprites[0].x - static_cast<float>(f.origin_x);
  };
  const float from = draw(1.0, 0);
  draw(1.1, 0);
  float last = from;
  for (double at = 1.12; at < 1.7; at += 0.02) {
    const float x = draw(at, 2);
    CHECK(x >= last - 0.6f);
    last = x;
  }
  CHECK(Near(last, draw(3.0, 2)) && last > from + 20.0f);
}

// 只有翻页箭头的描边在转，也要一直重画
void TestPagerOutlineMoves() {
  SceneTheme t;
  std::string error;
  CHECK(LoadSceneTheme(R"({"version":1,"name":"t","materials":{"p":{"base":"#303040"}},"ambient":{"intensity":1},"slots":{"panel":{"material":"p"},"pager":{"material":"p","outline":{"width":2,"colors":["#FF0000","#00FF00"],"speed":90}}}})", nullptr, t, error));
  CHECK(t.Animated());
}

// 光斑也吃染色和加上的光，没写时颜色原样
void TestHaloPose() {
  SceneTheme t;
  std::string error;
  CHECK(Load(R"("halos":[{"diameter":10,"color":"#FFFFFF","opacity":0.4},
    {"diameter":10,"color":"#8090A0","opacity":0.4,"states":[{"name":"a","tint":"#FF0000"}]},
    {"diameter":10,"color":"#FFFFFF","opacity":0.4,"states":[{"name":"a","glow":{"color":"#FFFFFF","intensity":1}}]},
    {"diameter":10,"color":"#8090A0","opacity":0.4,"states":[{"name":"a","bright":1}]}])", t, error));
  RenderSession session;
  SceneFrame f;
  CHECK(BuildScene(Lay(session, 3, 0), t, 2.0f, 0.0, f) && f.scene.halos.size() == 4);
  const auto& h = f.scene.halos;
  CHECK(h[1].color.r == 0x80 && h[1].color.g == 0 && h[1].color.b == 0 && h[1].opacity == h[0].opacity);
  CHECK(h[2].color.r == 255 && h[2].color.g == 255 && h[2].opacity > h[0].opacity * 1.9f);
  CHECK(h[3].color.r == 0x80 && h[3].color.g == 0x90 && h[3].color.b == 0xA0 && h[3].opacity == h[0].opacity);
}

// 挂在每个候选上时各走各的
void TestStatesEach() {
  SceneTheme t;
  std::string error;
  CHECK(Load(R"("halos":[{"anchor":"item","diameter":10,"color":"#FFFFFF","states":[{"name":"off","opacity":0.2,"ease":0},{"name":"on","ease":0}],
    "next":[{"on":"select","to":"on"},{"on":"leave","to":"off"}]}])", t, error));
  CHECK(!t.Animated());
  RenderSession session;
  for (const bool reduced : {false, true}) {
    SceneMotionState motion;
    SceneFrame f;
    const auto lit = [&](double at, int selected, const char* text = "你好") {
      CHECK(BuildSceneWithMotion(Lay(session, 3, selected, 0, false, text), t, 2.0f, at, motion, reduced, f));
      int on = -1, count = 0;
      for (size_t i = 0; i < f.scene.halos.size(); ++i) if (f.scene.halos[i].opacity > 0.9f) on = static_cast<int>(i), ++count;
      return count == 1 ? on : -1;
    };
    CHECK(lit(1.0, 0) == 0);
    CHECK(lit(1.1, 2) == 2);
    CHECK(lit(1.2, 1) == 1);
    CHECK(lit(1.3, 1, "再见") == 1);
    CHECK(lit(1.4, 0, "你好") == 0);
  }
  // 互相立刻切换也不会卡住
  CHECK(Load(R"("halos":[{"diameter":10,"color":"#FFFFFF","states":[{"name":"a","ease":0},{"name":"b","ease":0}],
    "next":[{"from":"a","after":0.05,"to":"b"},{"from":"b","after":0.05,"to":"a"},{"after":0.05,"to":"a"}]}])", t, error));
  SceneMotionState motion;
  SceneFrame f;
  for (const double at : {1.0, 1.4, 1.8, 90.0}) CHECK(BuildSceneWithMotion(Lay(session, 3, 0), t, 2.0f, at, motion, false, f));
}

void TestBadStates() {
  SceneTheme t;
  std::string error;
  const auto bad = [&](const std::string& states, const char* says) {
    const bool ok = Load(Dot("," + states), t, error);
    if (ok || error.find(says) == std::string::npos) std::cerr << states << " -> " << error << "\n";
    return !ok && error.find(says) != std::string::npos;
  };
  CHECK(bad(R"("next":[])", "needs 'states'"));
  CHECK(bad(R"("states":[])", "1 to 12"));
  CHECK(bad(R"("states":[{"name":""}])", "name"));
  CHECK(bad(R"("states":[{"name":"a"},{"name":"a"}])", "used twice"));
  CHECK(bad(R"("states":[{"name":"a","frames":[1]}])", "from 0 to 0"));
  CHECK(bad(R"("states":[{"name":"a","rise":1}])", "unknown key"));
  CHECK(bad(R"("states":[{"name":"a"}],"next":[{"on":"type","to":"b"}])", "name of a state"));
  CHECK(bad(R"("states":[{"name":"a"}],"next":[{"to":"a"}])", "either 'on' or 'after'"));
  CHECK(bad(R"("states":[{"name":"a"}],"next":[{"on":"type","after":1,"to":"a"}])", "either 'on' or 'after'"));
  CHECK(bad(R"("states":[{"name":"a"}],"next":[{"on":"type"}])", "needs 'to'"));
  CHECK(!Load(R"("halos":[{"color":"#FFFFFF","states":[{"name":"a","frames":[0]}]}])", t, error) && error.find("sprites only") != std::string::npos);
}

void TestBadInput() {
  const char* bad[] = {
      R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["ab"]}])", R"("sprites":[{"palette":{"a":"#FF0000"}}])", R"("sprites":[{"palette":{"a":"#FF0000"},"frames":[["a"],["aa"]]}])",
      R"("sprites":[{"palette":{"a":"#FF0000"},"rows":[]}])", R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a"],"anchor":"cell"}])",
      R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a"],"on":{"commit":{}}}])", R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a"],"stretch":{"cut_x":[0.8,0.2]}}])",
      R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a"],"route":{"along":"top","period":0.1}}])", R"("pixelate":{"cell":100})", R"("pixelate":{"text":40})", R"("pixelate":3)", R"("lights":[{"position":[0,0,10],"anchor":"item"}])",
  };
  for (const char* b : bad) {
    SceneTheme t;
    std::string e;
    if (Load(b, t, e) || e.empty()) std::cerr << b << "\n", CHECK(false);
  }
}

// 给输入行让出的地方按画出来的像素量：什么部件都算，细线、光晕和半透明的不算，换选和动作不改变结果
void TestClearance() {
  RenderSession session;
  std::string e;
  const auto measure = [&](const std::string& parts, int selected = 0, bool vertical = false) {
    SceneTheme t;
    if (!Load(parts, t, e)) std::cerr << e << "\n", CHECK(false);
    const DisplayList& l = Lay(session, 4, selected, 0, vertical);
    const RectF r = SceneClearance{}.Measure(l, t, 2.0f);
    return std::array<float, 4>{-r.top / 2.0f, (r.right - static_cast<float>(l.canvas_w)) / 2.0f, (r.bottom - static_cast<float>(l.canvas_h)) / 2.0f, -r.left / 2.0f};
  };
  const auto block = [](const std::string& extra, const std::string& size = "12") {
    return R"("sprites":[{"palette":{"a":"#FF0000"},"rows":["a"],"unit":)" + size + extra + "}]";
  };
  const std::array<float, 4> none{0.0f, 0.0f, 0.0f, 0.0f};
  CHECK(measure("") == none);
  // 画布在底板外留了 12 dp，下边 16 dp。12 dp 的方块挪到画布边上，露出一半。每个方向都一样
  const struct { const char* at; size_t side; } sides[] = {{R"(,"position":[0.5,0],"offset":[0,-12])", 0}, {R"(,"position":[1,0.5],"offset":[12,0])", 1}, {R"(,"position":[0.5,1],"offset":[0,16])", 2}, {R"(,"position":[0,0.5],"offset":[-12,0])", 3}};
  for (const auto& c : sides) {
    const auto got = measure(block(c.at));
    if (!Near(got[c.side], 6.0f, 2.1f)) std::cerr << c.at << " " << got[c.side] << "\n", CHECK(false);
  }
  CHECK(measure(block(R"(,"position":[0.5,0],"offset":[0,-24])", "2")) == none);
  CHECK(measure(block(R"(,"position":[0.5,0],"offset":[0,-24],"opacity":0.3)")) == none);
  CHECK(measure(R"("rings":[{"position":[0.5,0.5],"size":[1.2,3],"width":1,"color":"#FFFFFF"}])") == none);
  CHECK(measure(R"("halos":[{"position":[0.5,0],"diameter":60,"color":"#FFFFFF"}])") == none);
  // 跟着选中走的，选哪个都一样
  const std::string rider = block(R"(,"anchor":"selected","position":[0.5,0],"offset":[0,-60])", "20");
  for (const bool vertical : {false, true}) {
    const auto first = measure(rider, 0, vertical);
    CHECK(first[0] > 2.0f);
    for (int i = 1; i < 4; ++i) CHECK(measure(rider, i, vertical) == first);
  }
  // 带动效画时直接写进结果，动作进行中也不变
  SceneTheme t;
  CHECK(Load(block(R"(,"position":[0.5,0],"offset":[0,-18],"on":{"select":{"move":[0,-20]}})"), t, e));
  SceneMotionState state;
  SceneFrame f;
  CHECK(BuildSceneWithMotion(Lay(session, 4, 0), t, 2.0f, 1.0, state, false, f) && f.solid.top < -8.0f);
  const RectF rest = f.solid;
  CHECK(BuildSceneWithMotion(Lay(session, 4, 1), t, 2.0f, 1.05, state, false, f) && f.solid.top == rest.top && f.solid.bottom == rest.bottom);
}

}  // namespace

int RunScenePartsTests() {
  TestClearance();
  TestStretch();
  TestAnchors();
  TestReactions();
  TestRouteAndFrames();
  TestDeform();
  TestPixels();
  TestStates();
  TestHaloPose();
  TestLightAndRingProps();
  TestFollowWhileSliding();
  TestPagerOutlineMoves();
  TestStatesEach();
  TestBadStates();
  TestBadInput();
  return g_failed_parts;
}
