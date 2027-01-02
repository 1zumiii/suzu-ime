// 部件的通用属性（挂载、选中时的样子、动作、路线、伸缩）、贴图、表面花样与像素化的编辑

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>

#include "scene_editor.h"

namespace suzu::appearance {
namespace {

constexpr std::initializer_list<std::string_view> kProps{"anchor", "when", "selected", "ease", "follow", "on", "route", "stretch", "states", "next"};
constexpr std::initializer_list<std::string_view> kShared{"anchor", "when", "selected", "ease", "follow", "on", "states", "next"};  // 灯光、光环、光斑没有路线和伸缩
constexpr std::initializer_list<std::string_view> kModelOwn{"squash", "bend", "perspective", "refract", "texture"};
constexpr std::initializer_list<std::string_view> kSpriteOwn{"unit", "fps", "palette", "rows", "frames"};
constexpr std::initializer_list<std::string_view> kParticleOwn{"anchor", "when", "seed", "shape", "palette", "rows", "frames", "fps", "from", "side", "outward", "position", "offset", "span", "rate", "burst", "life", "speed", "direction", "spread", "gravity",
                                                              "drag", "sway", "size", "scale", "colors", "stops", "vary", "opacity", "fade", "twinkle", "spin", "tumble", "trail", "soft", "hollow", "bloom", "clear_text"};

bool OneOf(std::string_view key, std::initializer_list<std::string_view> all) { return std::find(all.begin(), all.end(), key) != all.end(); }

// 沿 path 走到最里面一层再写，中间没有的补上。value 为 null 即删掉；带 index 时改数组里的一个数，其余的取 defaults
bool Put(Value& owner, const Value& op, std::initializer_list<std::string_view> heads, std::initializer_list<std::string_view> more = {}) {
  const Value *path = op.Find("path"), *value = op.Find("value");
  if (path == nullptr || path->array.empty() || path->array.size() > 4 || value == nullptr) return false;
  for (const Value& step : path->array) if (!step.Is(Value::Kind::kString) || step.string.empty()) return false;
  if (!OneOf(path->array[0].string, heads) && !OneOf(path->array[0].string, more)) return false;
  const bool remove = value->Is(Value::Kind::kNull);
  Value* at = &owner;
  for (size_t i = 0; i + 1 < path->array.size(); ++i) {
    const std::string& key = path->array[i].string;
    Value* next = FindObject(*at, key);
    if (next == nullptr) {
      if (remove) return true;
      next = &Set(*at, key, Object());
    }
    at = next;
  }
  const std::string& leaf = path->array.back().string;
  if (remove) return Remove(*at, leaf), true;
  const Value* defaults = op.Find("defaults");
  if (defaults == nullptr) return Set(*at, leaf, *value), true;
  const double index = NumberOf(&op, "index", -1);
  if (!value->Is(Value::Kind::kNumber) || index < 0 || index >= static_cast<double>(defaults->array.size())) return false;
  const Value* old = at->Find(leaf);
  Value list = old != nullptr && old->array.size() == defaults->array.size() ? *old : *defaults;
  list.array[static_cast<size_t>(index)] = *value;
  return Set(*at, leaf, std::move(list)), true;
}

struct Fx { const char* name; const char* key; };
constexpr std::array<Fx, 3> kFx{{{"scanlines", "lines"}, {"noise", "noise"}, {"sweep", "sweep"}}};

Value FxStart(std::string_view key) {
  if (key == "lines") return Object({{"spacing", Number(3)}, {"width", Number(1)}, {"strength", Number(0.25)}, {"color", String("#000000")}});
  if (key == "noise") return Object({{"strength", Number(0.12)}, {"size", Number(1)}});
  return Object({{"strength", Number(0.3)}, {"width", Number(0.2)}, {"angle", Number(20)}, {"color", String("#FFFFFF")}, {"period", Number(4)}});
}

}  // namespace

bool PutPart(int kind, Value& part, const Value& op) {
  return kind == 6 ? Put(part, op, kParticleOwn) : kind == 5 ? Put(part, op, kProps, kSpriteOwn) : kind == 2 ? Put(part, op, kProps, kModelOwn) : Put(part, op, kShared);
}
bool PutSlot(Value& slot, const Value& op) { return Put(slot, op, {"surface"}); }
bool PutScene(Value& root, const Value& op) { return Put(root, op, {"pixelate", "hdr"}); }

// 一颗小星星，换成自己的图之前先看得见位置
Value NewSprite() {
  return Object({{"position", Numbers({0.5, 0})}, {"offset", Numbers({0, -12})}, {"unit", Number(2)}, {"palette", Object({{"a", String("#FFD75E")}, {"b", String("#E08A2C")}})},
                 {"rows", Strings({"...a...", "...a...", ".aaaaa.", "aaaaaaa", ".aaaaa.", ".abbba.", ".b...b."})}});
}

bool HasSurfaceFx(const Value* slot, std::string_view name) {
  for (const Fx& f : kFx) if (name == f.name) return FindObject(FindObject(slot, "surface"), f.key) != nullptr;
  return false;
}
void ListSurfaceFx(const Value* slot, Value& out) {
  for (const Fx& f : kFx) if (HasSurfaceFx(slot, f.name)) out.array.push_back(String(f.name));
}
bool SetSurfaceFx(Value& slot, std::string_view name, bool on) {
  for (const Fx& f : kFx) {
    if (name != f.name) continue;
    Value* all = FindObject(slot, "surface");
    if (all == nullptr && on) all = &Set(slot, "surface", Object());
    if (all == nullptr) return true;
    if (on) Set(*all, f.key, FxStart(f.key));
    else Remove(*all, f.key);
    if (all->object.empty()) Remove(slot, "surface");
    return true;
  }
  return false;
}

bool NeedsLightProps(const Value& root) {
  if (root.Find("groups") != nullptr) return true;
  for (const char* list : {"lights", "rings"}) {
    const Value* all = root.Find(list);
    if (all == nullptr) continue;
    for (const Value& p : all->array) {
      if (StringOf(&p, "anchor", "panel") == "item") return true;
      if (list[0] == 'l' && p.Find("shadow") != nullptr) return true;
      for (const std::string_view key : kShared) if (key != "anchor" && p.Find(key) != nullptr) return true;
    }
  }
  return false;
}

bool Traced(const Value& root) {
  const auto any = [&](const char* list, const auto& test) {
    const Value* all = root.Find(list);
    return all != nullptr && std::any_of(all->array.begin(), all->array.end(), [&](const Value& p) {
      const Value* hidden = p.Find("hidden");
      return !(hidden != nullptr && hidden->boolean) && test(p);
    });
  };
  return any("models", [](const Value& m) { return m.Find("refract") != nullptr; }) ||
         any("lights", [](const Value& l) { const Value* v = l.Find("shadow"); return v != nullptr && v->number > 0.0; });
}

// 每个引用 .glb 的地方：模型，以及铺了贴图的材质
void EachFile(const Value& root, const std::function<void(const Value& file)>& f) {
  const auto one = [&](const Value* owner) {
    const Value* file = owner != nullptr ? owner->Find("file") : nullptr;
    if (file != nullptr && file->Is(Value::Kind::kString) && !file->string.empty()) f(*file);
  };
  if (const Value* models = root.Find("models"); models != nullptr) for (const Value& m : models->array) one(&m);
  if (const Value* materials = FindObject(&root, "materials"); materials != nullptr) for (const auto& m : materials->object) one(FindObject(&m.second, "texture"));
}

// 引用到的文件名，不重复，先模型后材质
Value FilesOf(const Value& root) {
  Value out = Array();
  const auto low = [](std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
  };
  EachFile(root, [&](const Value& file) {
    if (std::none_of(out.array.begin(), out.array.end(), [&](const Value& have) { return low(have.string) == low(file.string); })) out.array.push_back(file);
  });
  return out;
}

bool RenameFile(Value& root, std::string_view from, std::string_view to) {
  if (from.empty() || to.empty()) return false;
  EachFile(root, [&](const Value& file) { if (file.string == from) const_cast<Value&>(file).string = to; });
  return true;
}

// 给底板铺贴图。file 为空即去掉；第一次铺时底色换成白，贴图才是原来的颜色
bool SetMaterialMap(Value& material, const Value& op) {
  const Value* file = op.Find("file");
  Value* own = FindObject(material, "texture");
  if (file != nullptr && file->string.empty()) return Remove(material, "texture"), true;
  if (own == nullptr) {
    if (file == nullptr) return false;
    Set(material, "base", String("#FFFFFF")), Remove(material, "gradient");
    own = &Set(material, "texture", Object());
  }
  for (const char* key : {"file", "size", "offset", "relief"}) if (const Value* v = op.Find(key); v != nullptr) Set(*own, key, *v);
  return true;
}

bool NeedsTextures(const Value& root) {
  const Value *models = root.Find("models"), *materials = FindObject(&root, "materials");
  return (models != nullptr && std::any_of(models->array.begin(), models->array.end(), [](const Value& m) { return m.Find("texture") != nullptr; })) ||
         (materials != nullptr && std::any_of(materials->object.begin(), materials->object.end(), [](const auto& m) { return m.second.Find("texture") != nullptr; }));
}

bool NeedsRefraction(const Value& root) {
  if (NeedsTextures(root)) return true;
  const Value* particles = root.Find("particles");
  if (root.Find("hdr") != nullptr || (particles != nullptr && !particles->array.empty())) return true;
  const Value *models = root.Find("models"), *slots = FindObject(&root, "slots");
  if (models != nullptr && std::any_of(models->array.begin(), models->array.end(), [](const Value& m) { return m.Find("refract") != nullptr; })) return true;
  return slots != nullptr && std::any_of(slots->object.begin(), slots->object.end(), [](const auto& s) {
    const Value* glass = FindObject(&s.second, "glass");
    return glass != nullptr && glass->Find("dispersion") != nullptr;
  });
}

bool NeedsPartProps(const Value& root) {
  const Value* sprites = root.Find("sprites");
  const Value* layout = root.Find("layout");
  if (layout != nullptr && layout->Find("compact") != nullptr) return true;
  if (root.Find("pixelate") != nullptr || (sprites != nullptr && !sprites->array.empty())) return true;
  for (const char* list : {"lights", "models", "rings", "halos"}) {
    const Value* all = root.Find(list);
    if (all == nullptr) continue;
    for (const Value& p : all->array) {
      if (const std::string at = StringOf(&p, "anchor", "panel"); at != "panel" && at != "selected") return true;
      for (const std::string_view key : kProps) if (key != "anchor" && p.Find(key) != nullptr) return true;
      for (const std::string_view key : kModelOwn) if (p.Find(key) != nullptr) return true;
    }
  }
  const Value* slots = FindObject(&root, "slots");
  return slots != nullptr && std::any_of(slots->object.begin(), slots->object.end(), [](const auto& s) { return FindObject(&s.second, "surface") != nullptr; });
}

}  // namespace suzu::appearance
