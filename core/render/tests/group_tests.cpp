// 部件的分组：大纲怎么排、拖进拖出时前后怎么变、改名和解散，以及分组不影响画面
#include <string>

#include "../src/appearance/json_edit.h"
#include "../src/appearance/scene_editor.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {
using namespace suzu::appearance;

std::string scene;
Value Do(const std::string& ops) {
  Value args = Object({{"scene", String(scene)}}), list;
  std::string error;
  CHECK(suzu::render::json::Parse(ops, list, error));
  Set(args, "ops", std::move(list));
  Value out = SceneEdit(args);
  if (const Value* next = out.Find("scene"); next != nullptr) scene = next->string;
  return out;
}
bool Fails(const std::string& ops) {
  const std::string before = scene;
  const bool failed = Do(ops).Find("error") != nullptr;
  return failed && scene == before;
}
// 大纲写成一行字：组为 名字( … )，候选框为 |
std::string Outline() {
  const Value view = *Do("[]").Find("view");
  std::string out, open;
  const auto name = [&](const Value& row) {
    for (const Value& p : view.Find("parts")->array) {
      if (p.Find("kind")->number == row.Find("part")->array[0].number && p.Find("index")->number == row.Find("part")->array[1].number) return p.Find("name")->string;
    }
    return std::string("?");
  };
  for (const Value& row : view.Find("outline")->array) {
    const std::string kind = row.Find("row")->string, group = row.Find("group")->string;
    if (!open.empty() && (kind == "group" || group != open)) out += ") ", open.clear();
    if (kind == "group") out += group + "( ", open = group;
    else out += (kind == "box" ? "|" : name(row)) + " ";
  }
  return open.empty() ? out : out + ") ";
}

void Reset() {
  scene = R"({"version":1,"name":"t","materials":{"p":{"base":"#112233"}},"slots":{"item":{"material":"p"},"selected":{"material":"p"}},"text":{"text":"#ffffff","selected":"#ffffff","label":"#ffffff"},
    "lights":[{"name":"L1","position":[0.5,0,60]},{"name":"L2","position":[0.5,1,60]}],
    "halos":[{"name":"a","color":"#ffffff","z":30},{"name":"b","color":"#ffffff","z":20},{"name":"c","color":"#ffffff","z":10},{"name":"d","color":"#ffffff","z":-10},{"name":"e","color":"#ffffff","z":-20}]})";
}

void TestOutline() {
  Reset();
  CHECK(Outline() == "L1 L2 a b c | d e ");
  // 归类不动前后，组排在最前面的成员那里
  Do(R"([{"op":"part.group","part":[4,1],"group":"叶"},{"op":"part.group","part":[4,4],"group":"叶"},{"op":"part.group","part":[1,1],"group":"叶"},{"op":"group.add","group":"空"}])");
  CHECK(Outline() == "空( ) L1 a 叶( L2 b e ) c | d ");
  CHECK(Do("[]").Find("view")->Find("needs")->string == "4.2.0");
  Do(R"([{"op":"part.group","part":[1,0],"group":"光"}])");
  CHECK(Outline() == "空( ) 光( L1 ) a 叶( L2 b e ) c | d ");
  CHECK(Fails(R"([{"op":"group.add","group":"叶"}])") && Fails(R"([{"op":"group.add","group":" "}])") && Fails(R"([{"op":"group.rename","group":"叶","to":"空"}])"));
  Do(R"([{"op":"group.rename","group":"叶","to":"蕨"}])");
  CHECK(Outline() == "空( ) 光( L1 ) a 蕨( L2 b e ) c | d ");
  Do(R"([{"op":"group.remove","group":"蕨"},{"op":"group.remove","group":"空"},{"op":"group.remove","group":"光"}])");
  CHECK(Outline() == "L1 L2 a b c | d e " && scene.find("group") == std::string::npos);
}

void TestPlace() {
  Reset();
  Do(R"([{"op":"part.group","part":[4,0],"group":"g"},{"op":"part.group","part":[4,1],"group":"g"}])");
  CHECK(Outline() == "L1 L2 g( a b ) c | d e ");
  Do(R"([{"op":"part.group","part":[4,4],"group":"g","near":[4,0],"side":"back"}])");   // 放到组里两行之间
  CHECK(Outline() == "L1 L2 g( a e b ) c | d ");
  Do(R"([{"op":"part.group","part":[4,0],"group":"","near":[0,0],"side":"back"}])");   // 拖出来，放到候选框后面
  CHECK(Outline() == "L1 L2 g( e b ) c | a d ");
  const std::string before = scene;
  Do(R"([{"op":"part.group","part":[4,1],"group":"g","near":[4,4],"side":"back"}])");   // 本来就在那里
  CHECK(scene == before);
  Do(R"([{"op":"part.group","part":[1,0],"group":"g","near":[4,4],"side":"front"}])");   // 灯光只归类
  CHECK(Outline() == "L2 g( L1 e b ) c | a d ");
  const std::string kept = scene;
  Do(R"([{"op":"group.remove","group":"g"}])");
  CHECK(Outline() == "L1 L2 e b c | a d ");
  scene = kept;
  Do(R"([{"op":"group.remove","group":"g","parts":true}])");
  CHECK(Outline() == "L2 c | a d " && scene.find("group") == std::string::npos);
}

void TestLoad() {
  Reset();
  const auto load = [](const std::string& text, std::string& error) {
    suzu::render::SceneTheme t;
    return suzu::render::LoadSceneTheme(text, nullptr, t, error);
  };
  std::string error;
  Do(R"([{"op":"part.group","part":[4,1],"group":"叶"},{"op":"part.group","part":[1,1],"group":"叶"}])");
  CHECK(load(scene, error));
  if (!error.empty()) std::cerr << error << "\n";
  Do(R"([{"op":"part.set","part":[4,1],"key":"group","value":"没有这组"}])");
  CHECK(!load(scene, error) && error.find("group") != std::string::npos);
}
}  // namespace

void RunGroupTests() {
  TestOutline();
  TestPlace();
  TestLoad();
}
