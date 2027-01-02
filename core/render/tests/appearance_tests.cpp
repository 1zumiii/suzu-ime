#include "suzu/appearance/appearance.h"

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "../src/appearance/json_edit.h"
#include "../src/appearance/scene_editor.h"
#include "suzu/appearance/c_api.h"
#include "suzu/render/scene_theme.h"
#include "test_util.h"

namespace {

using namespace suzu::appearance;

Value Ask(const char* method, const Value& args) {
  Value out;
  std::string error;
  CHECK(suzu::render::json::Parse(Call(method, Write(args)), out, error));
  return out;
}
Value Json(const std::string& text) {
  Value out;
  std::string error;
  CHECK(suzu::render::json::Parse(text, out, error));
  return out;
}
bool Has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

// 通用属性经编辑操作写出来的，引擎都要读得懂
void TestPartProps() {
  const std::string blank = R"({"version":1,"name":"t","materials":{"a":{"base":"#202020"}},"slots":{"panel":{"material":"a"}}})";
  auto edit = [](const std::string& scene, const std::string& ops) {
    Value args = Json(R"({"ops":)" + ops + "}");
    Set(args, "scene", String(scene));
    return Ask("scene.edit", args);
  };
  auto loads = [](const Value& r) {
    suzu::render::SceneTheme theme;
    std::string error;
    const bool ok = suzu::render::LoadSceneTheme(StringOf(&r, "scene"), {}, theme, error);
    if (!ok) std::cerr << error << "\n";
    return ok;
  };
  Value r = edit(blank, R"([{"op":"part.add","kind":5},{"op":"part.put","part":[5,0],"path":["anchor"],"value":"item"},
    {"op":"part.put","part":[5,0],"path":["on","select","move"],"index":1,"value":-6,"defaults":[0,0]},
    {"op":"part.put","part":[5,0],"path":["route"],"value":{"along":"top","back":false}},
    {"op":"part.put","part":[5,0],"path":["selected"],"value":{"scale":1.2}},
    {"op":"part.put","part":[5,0],"path":["stretch","axis"],"value":"x"},
    {"op":"scene.put","path":["pixelate"],"value":{"cell":2}},
    {"op":"effect","slot":"panel","name":"scanlines","on":true},{"op":"effect","slot":"panel","name":"noise","on":true},{"op":"effect","slot":"panel","name":"sweep","on":true},
    {"op":"slot.put","slot":"panel","path":["surface","lines","strength"],"value":0.5}])");
  CHECK(r.Find("error") == nullptr && loads(r));
  const std::string made = StringOf(&r, "scene");
  CHECK(Has(made, "\"pixelate\"") && Has(Write(r), "-6") && StringOf(r.Find("view"), "needs") == kPartPropsSince);
  CHECK(r.Find("view")->Find("parts")->array.size() == 1 && r.Find("view")->Find("layers")->array.size() == 2);
  // 全部去掉后回到不限版本
  r = edit(made, R"([{"op":"part.delete","part":[5,0]},{"op":"scene.put","path":["pixelate"],"value":null},{"op":"effect","slot":"panel","name":"scanlines","on":false},
    {"op":"effect","slot":"panel","name":"noise","on":false},{"op":"effect","slot":"panel","name":"sweep","on":false}])");
  CHECK(loads(r) && StringOf(r.Find("view"), "needs").empty() && !Has(StringOf(&r, "scene"), "surface"));
  r = edit(blank, R"([{"op":"scene.put","path":["hdr","strength"],"value":0.7}])");
  CHECK(loads(r) && StringOf(r.Find("view"), "needs") == kLightPropsSince);
  CHECK(StringOf(edit(StringOf(&r, "scene"), R"([{"op":"scene.put","path":["hdr"],"value":null}])").Find("view"), "needs").empty());
  // 别的键不从这里改，灯光只换挂在哪
  for (const char* bad : {R"([{"op":"scene.put","path":["materials"],"value":null}])", R"([{"op":"part.add","kind":1},{"op":"part.put","part":[1,0],"path":["route"],"value":{}}])"}) {
    CHECK(edit(blank, bad).Find("error") != nullptr);
  }
}

void TestFlat() {
  std::string out, error;
  CHECK(Validate("{}", out, error) && Has(out, "\"version\":2") && Has(out, "\"corner_radius\":6,") && !Has(out, "\"other_theme\""));
  // 校验说明哪一项不对，整理则取默认值或收进范围
  CHECK(!Validate(R"({"font_size":99})", out, error) && error == "font_size 必须在 12 到 24 之间");
  CHECK(!Validate(R"({"theme":"neon"})", out, error) && Has(error, "theme"));
  CHECK(Normalize("\xEF\xBB\xBF{\"font_size\":99,\"theme\":\"neon\",\"color_text\":\"#a1b2c3\",\"nested\":{\"a\":[1]},\"label_font_weight\":5,\"pager_spacing\":-0.5}", out));
  CHECK(Has(out, "\"font_size\":24,") && Has(out, "\"theme\":\"system\"") && Has(out, "#A1B2C3") && !Has(out, "nested"));
  CHECK(Has(out, "\"label_font_weight\":100") && Has(out, "\"pager_spacing\":-1"));
  // 超出 double 范围的数只影响它自己
  CHECK(Normalize(R"({"font_size":1e400,"corner_radius":9})", out) && Has(out, "\"font_size\":16,") && Has(out, "\"corner_radius\":9,"));
  CHECK(!Normalize("{\"font_size\":20,\"theme\":\"da", out) && !Normalize("", out) && !Normalize("[]", out));
  // 整理过的再整理一遍不变
  std::string again;
  CHECK(Normalize(R"({"frame_mode":"pieces","frame_piece_top":"a.png","frame_scale":3,"frame_pixelated":true,"other_style_saved":true,"experimental_shader":"crystal"})", out));
  CHECK(Normalize(out, again) && again == out);
  CHECK(Has(out, "\"frame_part_top_scale\":3") && Has(out, "\"decorations_enabled\":true") && Has(out, "\"scene_theme\":\"crystal\"") && !Has(out, "frame_part_left_"));
}

void TestStyles() {
  Value flat = Json(R"({"corner_radius":10,"highlight_border_left":3,"border_segmented":true})");
  Value on = Ask("set_decorations", Object({{"flat", flat}, {"on", Bool(true)}}));
  CHECK(NumberOf(&on, "corner_radius", 0) == 10 && FlagOf(&on, "decorations_enabled") && !FlagOf(&on, "other_style_saved"));
  Set(on, "corner_radius", Number(2));
  Set(on, "scene_theme", String("crystal"));
  const Value off = Ask("set_decorations", Object({{"flat", on}, {"on", Bool(false)}}));
  CHECK(NumberOf(&off, "corner_radius", 0) == 2 && StringOf(&off, "scene_theme") == "crystal" && NumberOf(&off, "highlight_border_left", 0) == 3 && !FlagOf(&off, "decorations_enabled"));
  // 旧文件里存过另一套样式的，开关装饰也不换成它
  const Value old = Ask("set_decorations", Object({{"flat", Json(R"({"corner_radius":4,"other_style_saved":true,"other_corner_radius":9})")}, {"on", Bool(true)}}));
  CHECK(NumberOf(&old, "corner_radius", 0) == 4);

  // 装饰开关不同：本机当前的样式变成另一套；行为项沿用本机
  const Value mixed = Ask("adopt", Object({{"imported", Json(R"({"corner_radius":1,"page_size":9,"decorations_enabled":true})")}, {"current", off}}));
  CHECK(NumberOf(&mixed, "corner_radius", 0) == 1 && NumberOf(&mixed, "other_corner_radius", 0) == 2 && NumberOf(&mixed, "page_size", 0) == 5);

  // 外观包来回一趟不变；没用到新描边时不写新键
  const std::string rich = R"({"theme":"custom","frame_mode":"pieces","frame_piece_top_left":"a.png","frame_piece_top_left_source":"b.png","widget_image":"w.png","decorations_enabled":true,"font_size":18})";
  Value names = Object({{"a.png", String("01-a.png")}, {"b.png", String("b.png")}});
  Value package = Ask("to_package", Object({{"flat", Json(rich)}, {"names", names}, {"colors", Object({{"color_text", String("#010203")}})}}));
  CHECK(StringOf(FindObject(&package, "framePieces"), "topLeft") == "01-a.png" && StringOf(&package, "textColorHex") == "#010203" && StringOf(&package, "widgetImage") == "w.png");
  CHECK(package.Find("borderSegmented") == nullptr && package.Find("highlightBorderWidth") == nullptr && package.Find("pagerFontSize") == nullptr && package.Find("pageSize") == nullptr);
  const Value back = Ask("from_package", Object({{"package", package}}));
  CHECK(StringOf(&back, "frame_piece_top_left") == "01-a.png" && StringOf(&back, "color_text") == "#010203" && NumberOf(&back, "font_size", 0) == 18);
  Set(flat, "highlight_border_segmented", Bool(true));
  package = Ask("to_package", Object({{"flat", flat}}));
  CHECK(FlagOf(&package, "borderSegmented") && FlagOf(&package, "highlightBorderSegmented") && NumberOf(&package, "highlightBorderLeft", 0) == 3);

  // 文字平移：收进范围，没动过不写，动过的旧版画不对
  const Value shifted = Ask("to_package", Object({{"flat", Json(R"({"label_offset_x":-3,"text_offset_y":99,"comment_offset_x":0})")}}));
  CHECK(NumberOf(&shifted, "labelOffsetX", 0) == -3 && NumberOf(&shifted, "textOffsetY", 0) == 20 && shifted.Find("commentOffsetX") == nullptr);
  CHECK(StringOf(&shifted, "minAppVersion") == "3.1.0");
  const Value moved = Ask("from_package", Object({{"package", shifted}}));
  CHECK(NumberOf(&moved, "label_offset_x", 0) == -3 && NumberOf(&moved, "text_offset_y", 0) == 20);
  const Value styled = Ask("to_package", Object({{"flat", Json(R"({"comment_font_size":3,"panel_padding_left":0,"color_highlight_label":"#112233","label_font_family":"A","preedit_height":0})")}}));
  CHECK(NumberOf(&styled, "commentFontSize", 0) == 8 && NumberOf(&styled, "panelPaddingLeft", -1) == 0 && StringOf(&styled, "highlightLabelColorHex") == "#112233");
  CHECK(StringOf(&styled, "labelFontFamily") == "A" && styled.Find("preeditHeight") == nullptr && StringOf(&styled, "minAppVersion") == "3.1.0");
  CHECK(Ask("to_package", Object({{"flat", Json("{}")}})).Find("minAppVersion") == nullptr);
  CHECK(StringOf(FindObject(&(package = Ask("to_package", Object({{"flat", Json("{}")}, {"colors", Json(R"({"frame_piece_top":"a.png"})")}}))), "framePieces"), "top").empty());
  // 这一版才有的键，和旧版放不下的圆角
  for (const char* flat : {R"({"corner_top_left":0})", R"({"show_highlight":false})", R"({"text_italic":true})", R"({"comment_outline_color":"none"})", R"({"text_fill":"linear"})", R"({"label_shadow_blur":4})", R"({"corner_radius":24})"}) {
    CHECK(StringOf(&static_cast<const Value&>(Ask("to_package", Object({{"flat", Json(flat)}}))), "minAppVersion") == "3.4.0");
  }
  CHECK(Ask("to_package", Object({{"flat", Json(R"({"corner_radius":16})")}})).Find("minAppVersion") == nullptr);
  // 色标写法统一，写错的当没设
  const Value ramps = Ask("to_package", Object({{"flat", Json(R"({"text_fill_ramp":"#ff0000@0,#00FF00@0.50,#0000FF@1","label_fill_ramp":"#FF0000@0"})")}}));
  const Value* styles = FindObject(&ramps, "nodeStyles");
  CHECK(StringOf(styles, "textFillRamp") == "#FF0000@0,#00FF00@0.5,#0000FF@1" && StringOf(styles, "labelFillRamp").empty());
}

class Doc {
 public:
  explicit Doc(const Value& style) { Take(Ask("scene.blank", Object({{"name", String("我的场景")}, {"style", style}}))); }
  bool Do(const std::string& ops) {
    Value args = Object({{"scene", String(text)}, {"ops", Json("[" + ops + "]")}});
    const Value r = Ask("scene.edit", args);
    if (r.Find("error") != nullptr) return false;
    Take(r);
    return true;
  }
  const Value* Slot(const char* slot) const { return FindObject(FindObject(&view, "slots"), slot); }
  const Value* Line(const char* slot) const { return FindObject(Slot(slot), "outline"); }
  const Value* Material(const char* slot) const { return FindObject(Slot(slot), "material"); }
  bool Loads() const {
    suzu::render::SceneTheme t;
    std::string error;
    const bool ok = suzu::render::LoadSceneTheme(text, [](const std::string&, std::vector<uint8_t>&) { return false; }, t, error);
    if (!ok) std::cerr << error << "\n";
    return ok;
  }
  std::string text;
  Value view, added;

 private:
  void Take(const Value& r) {
    text = StringOf(&r, "scene");
    view = *r.Find("view");
    added = r.Find("added") != nullptr ? *r.Find("added") : Value{};
  }
};

void TestBlankScene() {
  // 普通样式的描边原样带进空白场景：单边的不变成四边
  Doc one(Json(R"({"border_per_side":true,"border_left":4,"border_color":"#8250df"})"));
  const Value* line = one.Line("panel");
  CHECK(FlagOf(line, "segmented") && one.Loads() && StringOf(&one.view, "needs") == "3.1.0");
  CHECK(line->Find("sides")->array[3].number == 4 && line->Find("sides")->array[0].number == 0 && line->Find("corners")->array[0].number == 0);
  Doc all(Json(R"({"border_width":2,"highlight_border_segmented":true,"highlight_border_left":3,"highlight_border_span_left":0.5,"highlight_border_round_caps":true})"));
  CHECK(!FlagOf(all.Line("panel"), "segmented") && NumberOf(all.Line("panel"), "width", 0) == 2);
  CHECK(FlagOf(all.Line("selected"), "round") && all.Line("selected")->Find("spans")->array[3].number == 0.5 && all.Loads());
  Doc none(Json(R"({"shadow_mode":"none"})"));
  CHECK(none.Line("panel") == nullptr && none.Line("selected") == nullptr && StringOf(&none.view, "needs").empty() && none.Loads());
}

void TestOutlineEdits() {
  Doc d(Json("{}"));
  CHECK(d.Do(R"({"op":"outline.segment","slot":"selected","group":"sides","index":3,"value":3},{"op":"outline.segment","slot":"selected","group":"spans","index":3,"value":0.4},
               {"op":"outline.round","slot":"selected","on":true},{"op":"outline.color","slot":"selected","end":false,"color":"#112233"})"));
  const Value* line = d.Line("selected");
  CHECK(line != nullptr && line->Find("sides")->array[3].number == 3 && line->Find("sides")->array[0].number == 0 && NumberOf(line, "width", 0) == 3 && d.Loads());
  // 四边一起调：保留占比和圆头
  CHECK(d.Do(R"({"op":"outline.width","slot":"selected","value":2})"));
  CHECK(d.Line("selected")->Find("corners")->array[2].number == 2 && FlagOf(d.Line("selected"), "round"));
  CHECK(d.Do(R"({"op":"outline.segmented","slot":"selected","on":false})") && !FlagOf(d.Line("selected"), "segmented") && NumberOf(d.Line("selected"), "width", 0) == 2);
  // 色标带位置；均匀排开时不写，旧版也能用
  CHECK(d.Do(R"({"op":"outline.ramp","slot":"selected","colors":["#FF0000","#00FF00","#0000FF"],"stops":[0,0.2,1]})") && d.Loads());
  CHECK(d.Line("selected")->Find("stops")->array[1].number == 0.2 && StringOf(&d.view, "needs") == "3.4.0");
  CHECK(d.Do(R"({"op":"outline.color","slot":"selected","end":true,"color":"#FFFFFF"})") && d.Line("selected")->Find("stops")->array[1].number == 0.2);
  CHECK(!d.Do(R"({"op":"outline.ramp","slot":"selected","colors":["#FF0000","#00FF00"],"stops":[0.5,0.2]})") && !d.Do(R"({"op":"outline.ramp","slot":"selected","colors":[]})"));
  CHECK(d.Do(R"({"op":"outline.ramp","slot":"selected","colors":["#FF0000","#00FF00","#0000FF"],"stops":[0,0.5,1]})") && d.text.find("stops") == std::string::npos);
  CHECK(d.Do(R"({"op":"outline.ramp","slot":"selected","colors":["#FF0000"],"stops":[0.4]})") && d.Line("selected")->Find("colors")->array.size() == 1 && d.Loads());
  CHECK(d.Do(R"({"op":"outline.width","slot":"selected","value":0})") && d.Line("selected") == nullptr);
  // 填充：两种颜色照旧版的写法存，三种的多写一份；发光时存的是光的颜色
  CHECK(d.Do(R"({"op":"material.ramp","slot":"selected","colors":["#FF0000","#0000FF"],"stops":[0,1]})") && d.Loads() && d.text.find("stops") == std::string::npos && StringOf(&d.view, "needs").empty());
  CHECK(d.Do(R"({"op":"material.ramp","slot":"selected","colors":["#FF0000","#00FF00","#0000FF"],"stops":[0,0.3,1]},{"op":"material.glow","slot":"selected","value":1})") && d.Loads());
  auto fill = [&] { return FindObject(FindObject(FindObject(d.view.Find("slots"), "selected"), "material"), "gradient"); };
  CHECK(StringOf(&d.view, "needs") == "3.4.0" && fill()->Find("stops")->array[1].number == 0.3);
  CHECK(d.Do(R"({"op":"material.color","slot":"selected","color":"#112233"},{"op":"material.gradient_color","slot":"selected","color":"#445566"})") && d.Loads());
  CHECK(fill()->Find("colors")->array[0].string == "#112233" && fill()->Find("colors")->array[1].string == "#00FF00" && fill()->Find("colors")->array[2].string == "#445566");
  CHECK(d.Do(R"({"op":"material.ramp","slot":"selected","colors":["#FF8800"]})") && fill() == nullptr && d.Loads() && StringOf(&d.view, "needs").empty());
  // 投影自己指定；换回按高度算时投影还在，移除时两份都没有
  auto shadow = [&] { return FindObject(FindObject(d.view.Find("slots"), "selected"), "shadow"); };
  CHECK(d.Do(R"({"op":"slot.shadow","slot":"selected","on":true},{"op":"slot.shadow_number","slot":"selected","key":"x","value":-99},{"op":"slot.shadow_color","slot":"selected","color":"#8250DFFF"})") && d.Loads());
  CHECK(NumberOf(shadow(), "x", 0) == -40 && StringOf(shadow(), "color") == "#8250DF" && StringOf(&d.view, "needs") == "3.4.0");
  CHECK(d.Do(R"({"op":"slot.shadow","slot":"selected","on":false})") && shadow() == nullptr && d.text.find("elevation") != std::string::npos);
  CHECK(d.Do(R"({"op":"slot.shadow","slot":"selected","on":true},{"op":"effect","slot":"selected","name":"shadow","on":false})") && shadow() == nullptr);
  // 选中底板可以没有
  CHECK(d.Do(R"({"op":"slot.enable","slot":"selected","on":false})") && d.Loads() && d.view.Find("slots")->Find("selected") == nullptr);
  CHECK(d.Do(R"({"op":"slot.enable","slot":"selected","on":true})") && d.Loads() && d.view.Find("slots")->Find("selected") != nullptr);
  CHECK(!d.Do(R"({"op":"outline.segment","slot":"selected","group":"size","index":0,"value":3})") && !d.Do(R"({"op":"nope"})") && !d.Do(R"({"op":"outline.width","slot":"foo","value":3})"));
}

void TestMaterialEdits() {
  Doc d(Json("{}"));
  // 共用的材质改一处时先分开
  Value shared = Json(d.text);
  Set(*FindObject(*FindObject(shared, "slots"), "selected"), "material", String("panel"));
  d.text = Write(shared);
  CHECK(d.Do(R"({"op":"material.number","slot":"selected","key":"roughness","value":0.2})"));
  CHECK(NumberOf(d.Material("panel"), "roughness", 0) == 1 && NumberOf(d.Material("selected"), "roughness", 0) == 0.2);
  // 发光与渐变：看上去的主色不变，关掉后换回来
  CHECK(d.Do(R"({"op":"material.color","slot":"panel","color":"#204060"},{"op":"material.gradient","slot":"panel","on":true},{"op":"material.glow","slot":"panel","value":1.5})"));
  CHECK(StringOf(d.Material("panel"), "color") == "#204060" && NumberOf(d.Material("panel"), "glow", 0) == 1.5 && FindObject(d.Material("panel"), "gradient") != nullptr && d.Loads());
  CHECK(d.Do(R"({"op":"material.glow","slot":"panel","value":0},{"op":"material.gradient","slot":"panel","on":false})"));
  CHECK(StringOf(d.Material("panel"), "color") == "#204060" && d.Material("panel")->Find("glow_color") == nullptr);
  // 改材质不加灯、不动环境光；补主灯是单独的一步，只补一次
  CHECK(!FlagOf(&d.view, "lit") && NumberOf(&d.view, "ambient", 0) == 1);
  CHECK(d.Do(R"({"op":"main_light","name":"主灯"})") && d.added.array.size() == 2 && FlagOf(&d.view, "lit") && NumberOf(&d.view, "ambient", 0) == 0.85);
  CHECK(d.Do(R"({"op":"main_light","name":"主灯"})") && d.added.array.empty() && d.view.Find("parts")->array.size() == 1);
  // 去掉整块底板：卡片成为底板，不再半透明
  CHECK(d.Do(R"({"op":"slot.enable","slot":"item","on":true})") && NumberOf(d.Material("item"), "opacity", 1) == 0.16);
  CHECK(d.Do(R"({"op":"slot.enable","slot":"panel","on":false})") && d.Slot("panel") == nullptr && NumberOf(d.Material("item"), "opacity", 0) == 1 && d.Loads());
  // 反光与最小间距：写回 0 即删掉键，用到时标出最低版本 3.3.0
  CHECK(NumberOf(d.Material("selected"), "reflect", -1) == 0 && StringOf(&d.view, "needs").empty());
  CHECK(d.Do(R"({"op":"material.number","slot":"selected","key":"reflect","value":0.2})") &&
        NumberOf(d.Material("selected"), "reflect", 0) == 0.2 && StringOf(&d.view, "needs") == "3.3.0" && d.Loads());
  CHECK(d.Do(R"({"op":"material.number","slot":"selected","key":"reflect","value":0})") &&
        !Has(d.text, "reflect") && StringOf(&d.view, "needs").empty());
  CHECK(d.Do(R"({"op":"layout","key":"item_height","value":37.5},{"op":"layout","key":"item_padding","value":10.5},{"op":"layout","key":"pager_shift","value":99})") &&
        NumberOf(FindObject(&d.view, "layout"), "item_height", 0) == 37.5 &&
        NumberOf(FindObject(&d.view, "layout"), "item_padding", 0) == 10.5 &&
        NumberOf(FindObject(&d.view, "layout"), "pager_shift", 0) == 40 &&
        StringOf(&d.view, "needs") == "3.3.0" && d.Loads());
  CHECK(!d.Do(R"({"op":"layout","key":"unknown","value":5})"));
  // 受光与底座：关掉后不留痕迹
  CHECK(d.Do(R"({"op":"material.lit","slot":"selected","on":false})") && !FlagOf(d.Material("selected"), "lit") && StringOf(&d.view, "needs") == "3.3.0" && d.Loads());
  CHECK(d.Do(R"({"op":"material.lit","slot":"selected","on":true})") && FlagOf(d.Material("selected"), "lit") && !Has(d.text, "\"lit\""));
  CHECK(d.Do(R"({"op":"slot.enable","slot":"base","on":true},{"op":"slot.side","slot":"base","index":1,"value":99})") && Has(d.text, "\"sides\"") && d.Slot("base")->Find("sides")->array[1].number == 24 && d.Loads());
  CHECK(!d.Do(R"({"op":"slot.side","slot":"selected","index":0,"value":5})") && d.Do(R"({"op":"slot.enable","slot":"base","on":false})") && d.Slot("base") == nullptr);
  CHECK(d.Do(R"({"op":"slot.enable","slot":"item","on":true},{"op":"slot.enable","slot":"pager","on":true})") && d.Slot("pager") != nullptr && d.Loads() && StringOf(&d.view, "needs") == "3.3.0");
  CHECK(!d.Do(R"({"op":"slot.pager","slot":"selected","on":true})") && d.Do(R"({"op":"material.color","slot":"pager","color":"#112233"})") && StringOf(d.Material("item"), "color") != "#112233" &&
        d.Do(R"({"op":"slot.enable","slot":"pager","on":false},{"op":"slot.enable","slot":"item","on":false})") && d.Slot("pager") == nullptr);
  CHECK(d.Do(R"({"op":"slot.enable","slot":"base","on":true},{"op":"slot.pager","slot":"base","on":true})") && FlagOf(d.Slot("base"), "pager") && d.Loads());
  CHECK(!d.Do(R"({"op":"slot.pager","slot":"item","on":true})") && d.Do(R"({"op":"slot.pager","slot":"base","on":false})") && !Has(d.text, "\"pager\":true") && d.Do(R"({"op":"slot.enable","slot":"base","on":false})"));
  // 效果加上才有，调到 0 仍留着，移除才没有
  for (const char* name : {"glow", "gradient", "texture", "reflect", "outline", "shadow"}) {
    const std::string before = d.text, op = std::string(R"({"op":"effect","slot":"selected","name":")") + name + "\",\"on\":";
    auto has = [&] {
      for (const Value& v : d.Slot("selected")->Find("effects")->array) if (v.string == name) return true;
      return false;
    };
    CHECK(d.Do((op + "false}").c_str()) && !has() && d.Do((op + "true}").c_str()) && has() && d.Loads());
    CHECK(d.Do(R"({"op":"material.number","slot":"selected","key":"reflect","value":0,"keep":true})"));
    if (std::string_view(name) == "glow") CHECK(d.Do(R"({"op":"material.glow","slot":"selected","value":0,"keep":true})") && has() && d.Loads());
    if (std::string_view(name) == "outline") CHECK(d.Do(R"({"op":"outline.width","slot":"selected","value":0,"keep":true})") && has() && d.Loads());
    if (std::string_view(name) == "shadow") CHECK(d.Do(R"({"op":"slot.number","slot":"selected","key":"elevation","value":0,"keep":true})") && has() && d.Loads());
    CHECK(has() && d.Do((op + "false}").c_str()) && !has() && d.Loads());
  }
  CHECK(!d.Do(R"({"op":"effect","slot":"selected","name":"nope","on":true})"));
  // 节点表里的每个键都在键表里，五种文字都能发光
  {
    Value table;
    std::string why;
    CHECK(suzu::render::json::Parse(Call("nodes", "{}"), table, why, true));
    const Value* nodes = table.Find("nodes");
    CHECK(nodes != nullptr && nodes->array.size() == 10);
    for (const Value& n : nodes->array) {
      if (StringOf(&n, "type") != "text") continue;
      for (const Value& state : n.Find("states")->array) {
        const Value* slots = FindObject(&n, state.string);
        CHECK(slots != nullptr && slots->Find("glow_color") != nullptr && slots->Find("color") != nullptr);
        for (const auto& [_, slot] : slots->object) CHECK(!StringOf(&slot, "key").empty() && !StringOf(&slot, "mac").empty());
      }
    }
  }
  // 早先的写法打开后换成四边和单独的箭头底板
  {
    Value old;
    std::string why;
    CHECK(suzu::render::json::Parse(R"({"slots":{"item":{"material":"a","pager":true},"base":{"material":"a","height":5}}})", old, why, true));
    UpgradeSlots(old);
    const Value* slots = FindObject(&old, "slots");
    CHECK(slots->Find("base")->Find("sides")->array[2].number == 5 && slots->Find("base")->Find("sides")->array[1].number == 0 && slots->Find("pager") != nullptr && slots->Find("item")->Find("pager") == nullptr);
    CHECK(suzu::render::json::Parse(R"({"slots":{"item":{"material":"a","pager":true},"base":{"material":"a","caps":true}}})", old, why, true));
    UpgradeSlots(old);
    slots = FindObject(&old, "slots");
    CHECK(slots->Find("base")->Find("sides")->array[3].number == 6 && FlagOf(slots->Find("base"), "pager") && slots->Find("pager") == nullptr);
  }
  // 纹理与微颤：关掉后不留痕迹
  CHECK(d.Do(R"({"op":"material.texture","slot":"selected","shape":"hex"},{"op":"material.dots_number","slot":"selected","key":"spacing","value":7})") && d.Loads());
  CHECK(d.Do(R"({"op":"material.texture","slot":"selected","shape":"square"})") && NumberOf(FindObject(d.Material("selected"), "dots"), "spacing", 0) == 7 &&
        StringOf(FindObject(d.Material("selected"), "dots"), "shape") == "square" && StringOf(&d.view, "needs") == "3.3.0");
  CHECK(StringOf(FindObject(d.Material("selected"), "dots"), "layer") == "front" &&
        d.Do(R"({"op":"material.texture_layer","slot":"selected","layer":"back"})") && !Has(d.text, "front") &&
        NumberOf(FindObject(d.Material("selected"), "dots"), "strength", 0) == 0.15 && d.Loads());
  CHECK(!d.Do(R"({"op":"material.texture","slot":"selected","shape":"star"})") && d.Do(R"({"op":"material.texture","slot":"selected","shape":"none"})") && !Has(d.text, "dots"));
  CHECK(d.Do(R"({"op":"select.tremor","key":"amount","value":0.5},{"op":"select.tremor","key":"flicker","value":9})") && NumberOf(FindObject(FindObject(FindObject(&d.view, "transitions"), "select"), "tremor"), "flicker", 0) == 1 && d.Loads() &&
        StringOf(&d.view, "needs") == "3.3.0");
  CHECK(d.Do(R"({"op":"select.tremor","key":"amount","value":0},{"op":"select.tremor","key":"flicker","value":0})") && !Has(d.text, "transitions"));
  CHECK(d.Do(R"({"op":"layout","key":"item_height","value":0},{"op":"layout","key":"item_padding","value":0},{"op":"layout","key":"pager_shift","value":0})") &&
        !Has(d.text, "layout") && StringOf(&d.view, "needs").empty());
}

void TestPartEdits() {
  Doc d(Json("{}"));
  CHECK(d.Do(R"({"op":"part.add","kind":3},{"op":"part.duplicate","part":[3,0],"suffix":" 副本"})") && d.added.array[1].number == 1);
  CHECK(d.Do(R"({"op":"part.set_item","part":[3,1],"key":"position","index":0,"value":0.5,"defaults":[0.5,0.5]})"));
  CHECK(d.view.Find("parts")->array[0].Find("linked")->array.size() == 1);
  CHECK(d.Do(R"({"op":"part.set","part":[3,1],"key":"ticks","value":12},{"op":"part.set","part":[3,1],"key":"hidden","value":true})"));
  CHECK(FlagOf(&d.view.Find("parts")->array[1], "sparse") && FlagOf(&d.view.Find("parts")->array[1], "hidden"));
  // 在矩形外：贴着边、按固定距离；拖到正中附近吸附
  CHECK(d.Do(R"({"op":"part.add","kind":4},{"op":"part.move","part":[4,0],"x":120,"y":-10,"w":100,"h":40})"));
  Value root = Json(d.text);
  const Value& halo = root.Find("halos")->array[0];
  CHECK(halo.Find("position")->array[0].number == 1 && halo.Find("offset")->array[0].number == 20 && halo.Find("offset")->array[1].number == -10);
  CHECK(d.Do(R"({"op":"part.move","part":[4,0],"x":51,"y":19,"w":100,"h":40})"));
  root = Json(d.text);
  CHECK(root.Find("halos")->array[0].Find("offset") == nullptr && root.Find("halos")->array[0].Find("position")->array[0].number == 0.5);
  CHECK(d.Do(R"({"op":"part.move","part":[4,0],"x":51,"y":19,"w":100,"h":40,"snap":0.5})"));  // 放大时吸附得近一些
  root = Json(d.text);
  CHECK(root.Find("halos")->array[0].Find("position")->array[0].number == 0.51);
  CHECK(d.Do(R"({"op":"part.animate_number","part":[4,0],"group":"motion","key":"amplitude","index":0,"value":3},{"op":"part.animate","part":[4,0],"group":"pulse","on":true})") && d.Loads());
  CHECK(d.Do(R"({"op":"part.set","part":[4,0],"key":"hidden","value":false},{"op":"part.delete","part":[3,0]})") && d.view.Find("parts")->array.size() == 2);
  CHECK(d.Do(R"({"op":"outline.left_bar","slot":"panel"})") && d.Loads());
  // 部件自带灯与软影（仅模型和光环支持）
  CHECK(!FlagOf(&d.view, "part_lit") && !d.Do(R"({"op":"part.light","part":[4,0],"on":true})"));
  CHECK(d.Do(R"({"op":"part.light","part":[3,0],"on":true},{"op":"part.light_color","part":[3,0],"color":"#F2CE86"},{"op":"part.light_number","part":[3,0],"key":"intensity","value":2.5},{"op":"part.light_number","part":[3,0],"key":"height","value":12},{"op":"part.light_pulse","part":[3,0],"on":true},{"op":"part.light_pulse_number","part":[3,0],"key":"amount","value":0.4},{"op":"part.light_pulse_number","part":[3,0],"key":"period","value":6},{"op":"part.light_pulse_number","part":[3,0],"key":"phase","value":90},{"op":"part.set","part":[3,0],"key":"shadow","value":0.5})") && d.Loads());
  CHECK(FlagOf(&d.view, "part_lit") && StringOf(&d.view, "needs") == "3.3.0");
  CHECK(d.Do(R"({"op":"part.light","part":[3,0],"on":false},{"op":"part.set","part":[3,0],"key":"shadow","value":null})") && !FlagOf(&d.view, "part_lit") && d.Loads());
  // 描边泛光与光环远近/泛光：设非零触发 3.3.0，归零清理
  CHECK(d.Do(R"({"op":"outline.number","slot":"panel","key":"bloom","value":0.7},{"op":"part.set","part":[3,0],"key":"depth","value":0.5},{"op":"part.set","part":[3,0],"key":"bloom","value":1.2})") && d.Loads());
  CHECK(NumberOf(FindObject(FindObject(FindObject(&d.view, "slots"), "panel"), "outline"), "bloom", 0) == 0.7 && StringOf(&d.view, "needs") == "3.3.0");
  CHECK(d.Do(R"({"op":"outline.number","slot":"panel","key":"bloom","value":0},{"op":"part.set","part":[3,0],"key":"depth","value":null},{"op":"part.set","part":[3,0],"key":"bloom","value":null})") && d.Loads());
  CHECK(NumberOf(FindObject(FindObject(FindObject(&d.view, "slots"), "panel"), "outline"), "bloom", -1) == 0);
  // 换选动效：滑动、原地亮起与亮一下，归零切回 jump 自动清理
  CHECK(d.Do(R"({"op":"select.style","style":"slide"},{"op":"select.feel","feel":"bounce"},{"op":"select.number","key":"duration","value":0.2},{"op":"select.pulse","key":"outline_bloom","value":1.2},{"op":"select.pulse","key":"scale","value":0.05})") && d.Loads());
  CHECK(StringOf(&d.view, "needs") == "3.3.0");
  CHECK(d.Do(R"({"op":"select.style","style":"glow"},{"op":"select.number","key":"rise","value":0.05},{"op":"select.number","key":"fade","value":0.35})") && d.Loads());
  CHECK(d.Do(R"({"op":"select.style","style":"jump"},{"op":"select.pulse","key":"outline_bloom","value":0},{"op":"select.pulse","key":"scale","value":0})") && d.Loads());
  CHECK(Json(d.text).Find("transitions") == nullptr);
  CHECK(!d.Do(R"({"op":"pour.number","key":"rise","value":0.5})"));  // 普通场景没有药液
  CHECK(!d.Do(R"({"op":"part.delete","part":[1,0]})") && !d.Do(R"({"op":"part.add","kind":2})") && d.Loads());
}

// 前后：默认位置不写 z，旧版照样能打开；挪动只改需要改的
void TestPartLayers() {
  Doc d(Json(R"({"name":"T"})"));
  auto order = [&] {
    std::string s;
    for (const Value& r : d.view.Find("layers")->array) s += "BLMRH"[static_cast<int>(r.array[0].number)] + std::to_string(static_cast<int>(r.array[1].number)) + " ";
    return s;
  };
  auto part = [&](int kind, int index) -> const Value* {
    for (const Value& p : d.view.Find("parts")->array) {
      if (p.Find("kind")->number == kind && p.Find("index")->number == index) return &p;
    }
    return nullptr;
  };
  auto z = [&](int kind, int index) { return NumberOf(part(kind, index), "z", -999); };
  CHECK(d.Do(R"({"op":"part.add","kind":3},{"op":"part.add","kind":3},{"op":"part.add","kind":4},{"op":"part.add","kind":4},{"op":"part.add_model","file":"a.glb"})"));
  CHECK(order() == "M0 R1 R0 B0 H1 H0 " && z(2, 0) == 5 && z(3, 0) == 0 && z(4, 0) == -20 && StringOf(&d.view, "needs").empty());

  // 模型在列表顶上，但光环的前半圈还盖着它：再上移就完全离开
  CHECK(!FlagOf(part(2, 0), "frontmost") && d.Do(R"({"op":"part.arrange","part":[2,0],"to":"forward"})") && z(2, 0) == 11 && FlagOf(part(2, 0), "frontmost"));
  CHECK(StringOf(&d.view, "needs") == "3.1.0");
  // 一行一行往下，越过候选框，直到最底
  for (const char* want : {"R1 M0 R0 B0 H1 H0 ", "R1 R0 M0 B0 H1 H0 ", "R1 R0 B0 M0 H1 H0 ", "R1 R0 B0 H1 M0 H0 ", "R1 R0 B0 H1 H0 M0 "}) {
    CHECK(d.Do(R"({"op":"part.arrange","part":[2,0],"to":"backward"})") && order() == want);
  }
  CHECK(FlagOf(part(2, 0), "backmost"));
  const std::string bottom = d.text;
  CHECK(d.Do(R"({"op":"part.arrange","part":[2,0],"to":"backward"})") && d.text == bottom);
  // 光环置顶、置底：整圈都过去
  CHECK(d.Do(R"({"op":"part.arrange","part":[3,0],"to":"front"})") && order().substr(0, 6) == "R0 R1 " && z(3, 0) > 10);
  CHECK(d.Do(R"({"op":"part.arrange","part":[3,0],"to":"back"})") && order().substr(15) == "R0 " && z(3, 0) < z(2, 0) - 10);
  // 拖到指定的行；超出范围的收到两头
  CHECK(d.Do(R"({"op":"part.place","part":[4,0],"row":0})") && order().substr(0, 3) == "H0 " && FlagOf(part(4, 0), "frontmost"));
  CHECK(d.Do(R"({"op":"part.place","part":[4,0],"row":2})") && order().substr(0, 9) == "R1 B0 H0 " && z(4, 0) < 0);
  CHECK(d.Do(R"({"op":"part.place","part":[4,0],"row":99})") && FlagOf(part(4, 0), "backmost"));

  // 反复置顶也不会用完范围，先后始终对
  for (int i = 0; i < 60; ++i) {
    CHECK(d.Do(i % 2 == 0 ? R"({"op":"part.arrange","part":[2,0],"to":"front"})" : R"({"op":"part.arrange","part":[3,1],"to":"front"})"));
    CHECK(order().substr(0, 3) == (i % 2 == 0 ? "M0 " : "R1 ") && FlagOf(i % 2 == 0 ? part(2, 0) : part(3, 1), "frontmost"));
  }
  // 回到默认位置就去掉 z，后面的模型用旧写法
  CHECK(d.Do(R"({"op":"part.depth","part":[2,0],"value":-5},{"op":"part.depth","part":[3,0],"value":0},{"op":"part.depth","part":[3,1],"value":0},{"op":"part.depth","part":[4,0],"value":-20},{"op":"part.depth","part":[4,1],"value":-20})"));
  CHECK(d.text.find("\"z\"") == std::string::npos && d.text.find("\"back\"") != std::string::npos && StringOf(&d.view, "needs").empty());
  CHECK(d.Do(R"({"op":"part.animate_number","part":[2,0],"group":"motion","key":"z","value":30})") && StringOf(&d.view, "needs") == "3.1.0");
  CHECK(d.Do(R"({"op":"part.animate_number","part":[2,0],"group":"motion","key":"z","value":0})") && StringOf(&d.view, "needs").empty());
  CHECK(d.Do(R"({"op":"part.add","kind":1})") && !d.Do(R"({"op":"part.arrange","part":[1,0],"to":"front"})") && !d.Do(R"({"op":"part.depth","part":[1,0],"value":3})"));
}

void TestIdentity() {
  auto id = [](const char* s) { return Ask("scene.identity", Object({{"id", String(s)}})); };
  Value v = id("crystal");
  CHECK(StringOf(&v, "kind") == "original" && StringOf(&v, "draft") == "draft-crystal" && StringOf(&v, "own_prefix") == "my-crystal-");
  v = id("draft-crystal");
  CHECK(StringOf(&v, "kind") == "draft" && StringOf(&v, "base") == "crystal" && StringOf(&v, "own_prefix") == "my-crystal-");
  v = id("my-a-b-0a1b2c");
  CHECK(StringOf(&v, "kind") == "own" && StringOf(&v, "base") == "a-b" && StringOf(&v, "draft") == "my-a-b-0a1b2c");
  v = id("my-crystal");
  CHECK(StringOf(&v, "kind") == "original");
}

// 渐变发光关掉时两端都要换回来：删掉底色的 emission 会挪动后面的 gradient
void TestGlowOffWithGradient() {
  const std::string scene = R"({"materials":{"a":{"base":"#0E3A48","emission":{"color":"#35CDF7","intensity":1.2},"gradient":{"base":"#301060","emission":{"color":"#A855F7"}},"grain":0.1}},"slots":{"selected":{"material":"a"}}})";
  const Value out = Ask("scene.edit", Object({{"scene", String(scene)}, {"ops", Json(R"([{"op":"material.glow","slot":"selected","value":0}])")}}));
  const std::string text = StringOf(&out, "scene");
  CHECK(!Has(text, "emission") && Has(text, "#35CDF7") && Has(text, "#A855F7") && Has(text, "grain"));
}

void TestBorderModes() {
  auto mode = [](const char* name, const char* mode, const std::string& flat) {
    return Json(Call("border_mode", std::string("{\"name\":\"") + name + "\",\"mode\":\"" + mode + "\",\"flat\":" + flat + "}"));
  };
  // 从四边模式转过来：边照旧，角取相邻两边里细的
  Value v = mode("border", "segments", R"({"border_per_side":true,"border_top":1,"border_right":0,"border_bottom":2,"border_left":3})");
  CHECK(FlagOf(&v, "border_segmented") && NumberOf(&v, "border_left", 0) == 3 && NumberOf(&v, "border_corner_top_left", -1) == 1 &&
        NumberOf(&v, "border_corner_top_right", -1) == 0 && NumberOf(&v, "border_corner_bottom_left", -1) == 2 && NumberOf(&v, "border_span_left", 0) == 0.8);
  v = mode("border", "whole", R"({"border_segmented":true,"border_top":1,"border_corner_top_left":2.5})");
  CHECK(!FlagOf(&v, "border_segmented") && NumberOf(&v, "border_width", 0) == 2.5 && v.Find("border_per_side") != nullptr);
  v = mode("highlight_border", "left_bar", R"({"highlight_border_width":2})");
  CHECK(FlagOf(&v, "highlight_border_segmented") && FlagOf(&v, "highlight_border_round_caps") && NumberOf(&v, "highlight_border_left", 0) == 3 &&
        NumberOf(&v, "highlight_border_top", -1) == 0 && NumberOf(&v, "highlight_border_corner_top_left", -1) == 0 && v.Find("highlight_border_per_side") == nullptr);
  CHECK(mode("border", "other", "{}").Find("error") != nullptr && mode("font", "whole", "{}").Find("error") != nullptr);
}

void TestSurroundingsEdits() {
  Doc d(Json("{}"));
  const std::string before = d.text;
  const auto needs = [&] { return StringOf(&d.view, "needs"); };
  CHECK(needs().empty());
  CHECK(d.Do(R"({"op":"environment","key":"intensity","value":0.8},{"op":"environment_color","key":"sky","color":"#112233"},{"op":"contact","value":0.6})") && d.Loads());
  CHECK(needs() == "3.4.0" && d.text.find("#112233") != std::string::npos);
  CHECK(d.Do(R"({"op":"environment_color","key":"sky","color":""})") && d.text.find("#112233") == std::string::npos && d.Loads());
  // 都调到 0 就和没加过一样，旧版也能打开
  CHECK(d.Do(R"({"op":"environment","key":"intensity","value":0},{"op":"contact","value":0})") && d.text == before && needs().empty());
  CHECK(!d.Do(R"({"op":"environment","key":"cube","value":1})"));
  CHECK(d.Do(R"({"op":"environment","key":"intensity","value":1},{"op":"environment","key":"size","value":9},{"op":"environment","key":"soft","value":0.25})") && d.Loads());
  const Value* env = FindObject(&d.view, "environment");
  CHECK(NumberOf(env, "size", 0) == 3 && NumberOf(env, "soft", 0) == 0.25 && StringOf(FindObject(env, "auto"), "sky").size() == 7);
  CHECK(d.Do(R"({"op":"environment","key":"intensity","value":0})") && d.text == before);
  // 玻璃：加上才能调，移除后和没加过一样
  CHECK(d.Do(R"({"op":"slot.enable","slot":"selected","on":true})"));
  const std::string plain = d.text;
  CHECK(!d.Do(R"({"op":"slot.glass","slot":"selected","key":"bend","value":0})"));
  CHECK(d.Do(R"({"op":"effect","slot":"selected","name":"glass","on":true})") && d.Loads() && needs() == "3.4.0");
  CHECK(d.Do(R"({"op":"slot.glass","slot":"selected","key":"bend","value":0},{"op":"slot.glass","slot":"selected","key":"thickness","value":99},{"op":"slot.glass_color","slot":"selected","color":"#AABBCC"})") && d.Loads());
  const Value* glass = FindObject(FindObject(FindObject(&d.view, "slots"), "selected"), "glass");
  CHECK(NumberOf(glass, "bend", 1) == 0 && NumberOf(glass, "thickness", 0) == 40 && NumberOf(glass, "soft", 0) == 0.07 && StringOf(glass, "color") == "#AABBCC");
  CHECK(!d.Do(R"({"op":"slot.glass","slot":"selected","key":"cube","value":1})"));
  // 色散要新版，调回 0 就不要了
  CHECK(d.Do(R"({"op":"slot.glass","slot":"selected","key":"dispersion","value":0.4})") && d.Loads() && needs() == "4.2.0");
  CHECK(d.Do(R"({"op":"slot.glass","slot":"selected","key":"dispersion","value":0})") && !Has(d.text, "dispersion") && needs() == "3.4.0");
  CHECK(d.Do(R"({"op":"effect","slot":"selected","name":"glass","on":false})") && d.text == plain);
}

void TestRefractionEdits() {
  Doc d(Json("{}"));
  const auto needs = [&] { return StringOf(&d.view, "needs"); };
  // 模型带透光的材质时，导入就写上；没有时文件和从前一样
  CHECK(d.Do(R"({"op":"part.add_model","file":"a.glb","name":"m"})") && !Has(d.text, "refract") && needs().empty());
  const std::string plain = d.text;
  CHECK(d.Do(R"({"op":"part.put","part":[2,0],"path":["refract"],"value":{}})") && Has(d.text, "refract") && needs() == "4.2.0");
  CHECK(d.Do(R"({"op":"part.put","part":[2,0],"path":["refract","ior"],"value":1.33})") && Has(d.text, "1.33"));
  CHECK(d.Do(R"({"op":"part.put","part":[2,0],"path":["refract"],"value":null})") && d.text == plain && needs().empty());
  CHECK(d.Do(R"({"op":"part.add_model","file":"b.glb","refract":true})") && Has(d.text, "refract") && needs() == "4.2.0");
  CHECK(d.Do(R"({"op":"part.add","kind":3})") && !d.Do(R"({"op":"part.put","part":[3,0],"path":["refract"],"value":{}})"));
}

void TestCApi() {
  char* text = suzu_appearance_call("schema", nullptr);
  CHECK(text != nullptr && std::strstr(text, "highlight_border_span_left") != nullptr);
  suzu_appearance_free(text);
  text = suzu_appearance_call("scene.edit", "{\"scene\":\"[]\"}");
  CHECK(text != nullptr && std::strstr(text, "error") != nullptr);
  suzu_appearance_free(text);
  text = suzu_appearance_call(nullptr, "{");
  CHECK(text != nullptr && std::strstr(text, "error") != nullptr);
  suzu_appearance_free(text);
}

}  // namespace

void RunAppearanceTests() {
  TestFlat();
  TestPartProps();
  TestStyles();
  TestBlankScene();
  TestOutlineEdits();
  TestMaterialEdits();
  TestPartEdits();
  TestPartLayers();
  TestIdentity();
  TestGlowOffWithGradient();
  TestBorderModes();
  TestSurroundingsEdits();
  TestRefractionEdits();
  TestCApi();
}
