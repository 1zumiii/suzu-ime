// 粒子：同一时刻总是同一张图、触发与叠加、数量上限、留在原地、范围、避开文字、坏数据、编辑操作
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "../src/appearance/scene_editor.h"
#include "suzu/render/display_list.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_particles.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::render;
using Pixels = std::vector<uint8_t>;

const DisplayList& Lay(RenderSession& session, int count, int selected = 0, int page = 0, const char* text = "你好") {
  CandidateSnapshot snap;
  for (int i = 0; i < count; ++i) {
    CandidateItem c;
    c.text = text, c.label = std::to_string(i + 1);
    snap.candidates.push_back(c);
  }
  snap.highlighted = selected, snap.page_no = page, snap.is_last_page = false;
  return session.Build(snap, Appearance{}, 2.0f, [](std::string_view s, TextRole, float px, int) { return TextMetrics{static_cast<float>(s.size()) / 3.0f * px, px * 1.25f, px * 0.9f}; });
}
bool Load(const std::string& particles, SceneTheme& t, std::string* why = nullptr, const std::string& more = "") {
  std::string error;
  const bool ok = LoadSceneTheme(R"({"version":1,"name":"t","materials":{"p":{"base":"#303040"},"s":{"base":"#905090"}},"slots":{"panel":{"material":"p"},"selected":{"material":"s"}},"ambient":{"intensity":1})" +
                                     more + (particles.empty() ? "" : ",\"particles\":[" + particles + "]") + "}", nullptr, t, error);
  if (why != nullptr) *why = error;
  return ok;
}
size_t Count(const SceneFrame& f) {
  size_t n = 0;
  for (const SceneParticles& g : f.scene.particles) n += g.all.size();
  return n;
}
std::string Preset(const char* id) {
  suzu::appearance::Value v = suzu::appearance::Object();
  return suzu::appearance::UseParticlePreset(v, id) ? suzu::appearance::Write(v) : std::string();
}
bool Same(const SceneParticle& a, const SceneParticle& b) { return a.x == b.x && a.y == b.y && a.half_w == b.half_w && a.angle == b.angle && a.opacity == b.opacity; }

// 只看时刻，不看怎么走到这一刻的
void TestTime() {
  SceneTheme t;
  CHECK(Load(Preset("stardust") + "," + Preset("sparks"), t) && t.Animated() && t.ReactTail() == 0.0f);
  RenderSession s;
  SceneMotionState a, b;
  SceneFrame fa, fb;
  const auto at = [&](SceneMotionState& st, SceneFrame& f, double now, int page) { CHECK(BuildSceneWithMotion(Lay(s, 5, 0, page), t, 2.0f, now, st, false, f)); };
  at(a, fa, 10.0, 0), at(b, fb, 10.0, 0);
  for (int i = 1; i <= 30; ++i) at(a, fa, 10.0 + i * 0.01, 0);
  at(a, fa, 10.5, 1), at(b, fb, 10.5, 1);
  for (int i = 1; i < 20; ++i) at(a, fa, 10.5 + i * 0.013, 1);
  at(a, fa, 10.8, 1), at(b, fb, 10.8, 1);
  CHECK(Count(fa) > 10 && Count(fa) == Count(fb) && fa.scene.particles.size() == fb.scene.particles.size());
  for (size_t i = 0; i < fa.scene.particles.size(); ++i) {
    const auto &x = fa.scene.particles[i].all, &y = fb.scene.particles[i].all;
    CHECK(x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), Same));
  }
  SceneRenderer r, q;
  Pixels one, two;
  CHECK(r.Render(fa.scene, one) && q.Render(fb.scene, two) && one == two);
  // 换个种子就是另一种样子；单独取一刻时只有一直冒的
  SceneTheme other;
  std::string seeded = Preset("stardust");
  seeded.insert(1, "\"seed\":7,");
  CHECK(Load(seeded, other) && BuildScene(Lay(s, 5), other, 2.0f, 10.8, fb) && Count(fb) > 5 && !Same(fa.scene.particles[0].all[0], fb.scene.particles[0].all[0]));
  CHECK(BuildScene(Lay(s, 5), t, 2.0f, 1e7, fb) && Count(fb) > 5 && BuildScene(Lay(s, 5), t, 2.0f, 0.0, fb) && Count(fb) > 5);
}

// 每种触发各喷一批，连着来就叠起来，消失完停止重画
void TestBursts() {
  SceneTheme t;
  CHECK(Load(R"({"burst":{"appear":5,"select":7,"page":11,"type":13},"life":[1,1],"fade":[0,0],"size":[3,3],"speed":[60,60],"clear_text":0})", t) && !t.Animated());
  RenderSession s;
  SceneMotionState st;
  SceneFrame f;
  const auto at = [&](double now, int selected, int page, const char* text = "你好") { CHECK(BuildSceneWithMotion(Lay(s, 5, selected, page, text), t, 2.0f, now, st, false, f)); return Count(f); };
  CHECK(at(1.0, 0, 0) == 5 && f.settling);
  CHECK(at(1.2, 1, 0) == 12 && at(1.3, 1, 1, "翻页") == 23 && at(1.4, 1, 1, "再见") == 36 && f.settling);
  CHECK(at(2.1, 1, 1, "再见") == 31 && at(2.35, 1, 1, "再见") == 13 && f.settling);
  const int w = f.scene.width, h = f.scene.height;
  CHECK(at(2.5, 1, 1, "再见") == 0 && !f.settling && f.scene.particles.empty() && f.scene.width == w && f.scene.height == h);
  // 试看，以及收起又很快弹出时当作接着打字
  st.reactions.Play(SceneEvent::kPage);
  CHECK(at(3.0, 1, 1, "再见") == 11 && f.settling);
  st.reactions.Play(static_cast<SceneEvent>(3));
  CHECK(at(3.1, 1, 1, "再见") == 24);
  st.Suspend();
  CHECK(at(3.2, 0, 0) == 13);
  st.Suspend();
  CHECK(at(99.0, 0, 0) == 5);
  // 减弱动态效果、动画速度为 0 时不画，也不占地方
  SceneFrame still;
  SceneMotionState calm;
  CHECK(BuildSceneWithMotion(Lay(s, 5), t, 2.0f, 1.0, calm, true, still) && Count(still) == 0 && !still.settling && still.scene.height < h);
  SceneAdjust stop;
  stop.speed = 0.0f;
  SceneTheme slow;
  CHECK(Load(Preset("snow"), slow) && slow.Animated());
  slow.Adjust(stop);
  CHECK(!slow.Animated() && BuildScene(Lay(s, 5), slow, 2.0f, 3.0, still) && Count(still) == 0);
}

// 再多也不超过上限，先出生的先走
void TestLimit() {
  std::string all;
  for (int i = 0; i < 6; ++i) all += std::string(i > 0 ? "," : "") + R"({"rate":120,"burst":{"type":120},"life":[12,12],"fade":[0,0],"clear_text":0,"seed":)" + std::to_string(i) + "}";
  SceneTheme t;
  CHECK(Load(all, t));
  RenderSession s;
  SceneMotionState st;
  SceneFrame f;
  for (int i = 0; i < 80; ++i) {
    CHECK(BuildSceneWithMotion(Lay(s, 5, 0, 0, i % 2 == 0 ? "你好" : "再见"), t, 2.0f, 20.0 + i * 0.03, st, false, f) && Count(f) <= kMaxParticles);
  }
  CHECK(Count(f) > kMaxParticles - 20 && st.reactions.Sparks()->Bursts().size() <= 32);
  SceneRenderer r;
  Pixels px;
  CHECK(r.Render(f.scene, px));
  // 最后一批都在
  CHECK(Load(R"({"burst":{"type":120},"life":[12,12],"fade":[0,0],"clear_text":0,"speed":[10,10]})", t));
  SceneMotionState late;
  for (int i = 0; i < 9; ++i) CHECK(BuildSceneWithMotion(Lay(s, 5, 0, 0, i % 2 == 0 ? "你好" : "再见"), t, 2.0f, 5.0 + i * 0.5, late, false, f));
  CHECK(Count(f) == kMaxParticles && f.scene.particles[0].all.back().x == f.scene.particles[0].all[kMaxParticles - 120].x);
}

// 候选框变窄，已经飞出去的留在原处，画布也还放得下；下一次排版变化后才收回
void TestStay() {
  SceneTheme t;
  CHECK(Load(R"({"from":"edge","side":"right","outward":true,"direction":0,"spread":0,"burst":{"page":40},"life":[2,2],"fade":[0,0],"speed":[10,40]})", t));
  RenderSession s;
  SceneMotionState st;
  SceneFrame a, b;
  CHECK(BuildSceneWithMotion(Lay(s, 9), t, 2.0f, 1.0, st, false, a) && BuildSceneWithMotion(Lay(s, 9, 0, 1, "翻页"), t, 2.0f, 1.1, st, false, a));
  CHECK(BuildSceneWithMotion(Lay(s, 9, 0, 1, "翻页"), t, 2.0f, 1.4999, st, false, a) && BuildSceneWithMotion(Lay(s, 2, 0, 1), t, 2.0f, 1.5, st, false, b) && Count(a) == 40 && Count(b) == 40);
  for (size_t i = 0; i < 40; ++i) {
    const SceneParticle &p = a.scene.particles[0].all[i], &q = b.scene.particles[0].all[i];
    CHECK(std::fabs((p.x - static_cast<float>(a.origin_x)) - (q.x - static_cast<float>(b.origin_x))) < 0.1f && q.x < static_cast<float>(b.scene.width));
  }
  const int wide = b.scene.width;
  CHECK(BuildSceneWithMotion(Lay(s, 2, 0, 1), t, 2.0f, 9.0, st, false, b) && b.scene.width == wide && Count(b) == 0);
  CHECK(BuildSceneWithMotion(Lay(s, 3, 0, 1), t, 2.0f, 9.1, st, false, b) && BuildSceneWithMotion(Lay(s, 2, 0, 1), t, 2.0f, 15.0, st, false, b) && b.scene.width < wide);
}

// 五组预设和极端的参数：都在画布以内，外扩不超过上限，两种画布都画得出来
void TestRange() {
  RenderSession s;
  const DisplayList& list = Lay(s, 5);
  const std::string art = R"("shape":"picture","palette":{"a":"#FF0000"},"frames":[["a."],[".a"]],"fps":8)";
  for (const std::string& one : {Preset("sparks"), Preset("stardust"), Preset("bubbles"), Preset("snow"), Preset("petals"), "{" + art + R"(,"rate":60,"tumble":2,"spin":[-1440,1440],"colors":["#00FF00"]})",
                                 std::string(R"({"rate":120,"life":[12,12],"speed":[800,800],"gravity":1000,"size":[40,40],"scale":[4,4],"shape":"spark","trail":0.3,"bloom":8})"),
                                 std::string(R"({"rate":120,"life":[0.05,12],"speed":[0,0],"gravity":-1000,"drag":12,"size":[0.5,0.5],"scale":[0,0],"shape":"star","hollow":1,"soft":1})"),
                                 std::string(R"({"rate":120,"from":"edge","outward":true,"shape":"square","hollow":1,"z":-20,"soft":1,"twinkle":1,"bloom":2})")}) {
    for (const char* more : {"", R"(,"hdr":{"strength":1})", R"(,"pixelate":{"cell":2})"}) {
      SceneTheme t;
      std::string why;
      CHECK(!one.empty() && Load(one, t, &why, more) && why.empty());
      SceneMotionState st;
      SceneFrame f;
      SceneRenderer r;
      r.SetHeadroom(2.5f);
      Pixels px;
      CHECK(BuildSceneWithMotion(list, t, 2.0f, 6.0, st, false, f));
      st.reactions.Play(SceneEvent::kPage);
      for (const double at : {7.0, 7.1, 7.4, 8.9}) {
        CHECK(BuildSceneWithMotion(list, t, 2.0f, at, st, false, f) && r.Render(f.scene, px));
        for (const SceneParticles& g : f.scene.particles) {
          for (const SceneParticle& p : g.all) CHECK(std::isfinite(p.x) && std::isfinite(p.y) && p.x >= 0.0f && p.y >= 0.0f && p.x <= static_cast<float>(f.scene.width) && p.y <= static_cast<float>(f.scene.height));
        }
      }
      CHECK(f.origin_y <= 2 * 170 && f.scene.height - f.origin_y - list.canvas_h <= 2 * 170 && f.origin_x <= 2 * 200);
      CHECK(r.Extended().empty() == (std::string(more).find("hdr") == std::string::npos));
    }
  }
}

// 经过文字时淡掉；在后面的被底板挡住；发光的开了高动态范围时比白色亮
void TestLook() {
  RenderSession s;
  const DisplayList& list = Lay(s, 5);
  const std::string over = R"({"from":"span","position":[0.5,0.5],"span":[1,0.2],"rate":100,"life":[1,1],"fade":[0,0],"speed":[0,0],"size":[3,3],"clear_text":)";
  SceneTheme a, b;
  SceneFrame fa, fb;
  CHECK(Load(over + "0}", a) && Load(over + "0.9}", b) && BuildScene(list, a, 2.0f, 3.0, fa) && BuildScene(list, b, 2.0f, 3.0, fb));
  float least = 1.0f, most = 0.0f;
  for (const SceneParticle& p : fb.scene.particles[0].all) least = std::min(least, p.opacity), most = std::max(most, p.opacity);
  CHECK(fa.scene.particles[0].all[0].opacity == 1.0f && least < 0.11f && most > 0.9f);
  SceneTheme plain, behind;
  SceneFrame fp, fh;
  SceneRenderer r;
  Pixels none, back;
  CHECK(Load("", plain) && Load(R"({"position":[0.5,0.5],"rate":50,"life":[1,1],"speed":[0,0],"size":[4,4],"z":-5})", behind));
  CHECK(BuildScene(list, plain, 2.0f, 3.0, fp) && BuildScene(list, behind, 2.0f, 3.0, fh) && r.Render(fp.scene, none) && r.Render(fh.scene, back));
  const auto pixel = [&](const SceneFrame& f, const Pixels& px) { return px[(static_cast<size_t>(f.origin_y + list.canvas_h / 2) * static_cast<size_t>(f.scene.width) + static_cast<size_t>(f.origin_x + list.canvas_w / 2)) * 4]; };
  CHECK(std::abs(pixel(fp, none) - pixel(fh, back)) <= 1);
  SceneTheme glow;
  CHECK(Load(R"({"position":[0.5,0],"rate":50,"life":[1,1],"speed":[0,0],"size":[6,6],"bloom":4,"clear_text":0})", glow, nullptr, R"(,"hdr":{"strength":1})") && BuildScene(list, glow, 2.0f, 3.0, fh) && r.Render(fh.scene, back) && r.Peak() > 1.1f);
}

void TestField() {
  SceneTheme t;
  CHECK(Load("", t) && t.particles.empty() && Load("{}", t) && t.particles.size() == 1 && !t.Animated());
  CHECK(Load(R"({"hidden":true,"rate":5},{"life":[3,1]})", t) && t.particles.size() == 1 && t.particles[0].source == 1 && t.particles[0].life[0] == 1.0f);
  for (const char* bad : {R"({"rate":121})", R"({"rate":-1})", R"({"burst":{"type":121}})", R"({"burst":{"hover":1}})", R"({"burst":3})", R"({"life":[0,1]})", R"({"life":1})", R"({"shape":"cube"})", R"({"shape":"picture"})",
                          R"({"anchor":"item"})", R"({"side":"none"})", R"({"colors":[]})", R"({"colors":["#FFFFFF","#FFFFFF","#FFFFFF","#FFFFFF","#FFFFFF"]})", R"({"colors":["red"]})", R"({"stops":[0]})",
                          R"({"colors":["#FFFFFF","#000000"],"stops":[1,0]})", R"({"model":"a.glb"})", R"({"sway":{"amplitude":4,"period":0}})", R"({"name":3})", "3", "{},{},{},{},{},{},{}"}) {
    std::string why;
    CHECK(!Load(bad, t, &why) && why.rfind("particles", 0) == 0);
  }
}

void TestEdit() {
  using namespace suzu::appearance;
  const auto edit = [](const std::string& scene, const std::string& ops) {
    Value args = Object({{"scene", String(scene)}}), list;
    std::string error;
    CHECK(suzu::render::json::Parse(ops, list, error));
    Set(args, "ops", std::move(list));
    return SceneEdit(args);
  };
  const std::string blank = R"({"version":1,"name":"t","materials":{"p":{"base":"#303040"}},"slots":{"panel":{"material":"p"}},"ambient":{"intensity":1}})";
  Value r = edit(blank, R"([{"op":"part.add","kind":6,"preset":"snow"},{"op":"part.set","part":[6,0],"key":"name","value":"雪"},{"op":"part.put","part":[6,0],"path":["burst","type"],"value":9},
    {"op":"part.put","part":[6,0],"path":["life"],"index":1,"value":7,"defaults":[0.6,1.2]},{"op":"part.depth","part":[6,0],"value":-5},{"op":"part.duplicate","part":[6,0],"suffix":" 2"}])");
  CHECK(StringOf(&r, "error").empty());
  const std::string json = StringOf(&r, "scene");
  SceneTheme t;
  std::string error;
  CHECK(LoadSceneTheme(json, nullptr, t, error) && t.particles.size() == 2 && t.particles[0].burst[3] == 9.0f && t.particles[0].life[1] == 7.0f && t.particles[0].z == -5.0f && t.particles[1].seed == 2);
  Value args = Object({{"scene", String(json)}});
  const Value view = SceneView(args);
  const Value* inner = view.Find("view") != nullptr ? view.Find("view") : &view;
  CHECK(StringOf(inner, "needs") == kLightPropsSince && inner->Find("parts") != nullptr && inner->Find("parts")->array.size() == 2);
  // 换一组参数，名字、前后不变
  r = edit(json, R"([{"op":"part.preset","part":[6,0],"preset":"sparks"},{"op":"part.delete","part":[6,1]}])");
  CHECK(LoadSceneTheme(StringOf(&r, "scene"), nullptr, t, error) && t.particles.size() == 1 && t.particles[0].shape == ParticleShape::kSpark && t.particles[0].z == -5.0f && StringOf(&r, "scene").find("雪") != std::string::npos);
  for (const char* bad : {R"([{"op":"part.add","kind":6,"preset":"rain"}])", R"([{"op":"part.add","kind":7}])", R"([{"op":"part.put","part":[6,0],"path":["route"],"value":{}}])"}) {
    const Value out = edit(StringOf(&r, "scene"), bad);
    CHECK(!StringOf(&out, "error").empty());
  }
}

}  // namespace

void RunParticleTests() {
  TestTime();
  TestBursts();
  TestLimit();
  TestStay();
  TestRange();
  TestLook();
  TestField();
  TestEdit();
}
