#include "scene_editor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <tuple>
#include <utility>

#include "suzu/render/scene.h"

namespace suzu::appearance {
namespace {

// 部件种类的序号与 render::ScenePartKind 相同
constexpr std::array<const char*, 7> kLists{"", "lights", "models", "rings", "halos", "sprites", "particles"};
enum Kind { kNone, kLight, kModel, kRing, kHalo, kSprite, kParticles };
constexpr std::array<const char*, 6> kSlots{"panel", "item", "header", "selected", "base", "pager"};
constexpr std::array<const char*, 4> kSides{"sides", "corners", "spans", "caps"};

double Round(double v, double unit) { return std::round(v * unit) / unit; }
double Ratio(double v, double lo, double hi) { return Round(std::clamp(v, lo, hi), 10000); }
double Distance(double v) { return Round(std::clamp(v, -200.0, 200.0), 10); }

bool IsHex(const std::string& s) {
  return (s.size() == 7 || s.size() == 9) && s[0] == '#' && s.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
}
// 场景的颜色没有不透明度，只留前六位
std::string Opaque(const std::string& s) { return IsHex(s) ? s.substr(0, 7) : std::string(); }
std::string Upper(std::string s) {
  for (char& c : s) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return s;
}
std::string Darker(const std::string& hex) {
  if (Opaque(hex).empty()) return hex;
  static constexpr char digits[] = "0123456789ABCDEF";
  std::string out = "#";
  for (size_t i = 1; i < 7; i += 2) {
    const int v = static_cast<int>(std::stoi(hex.substr(i, 2), nullptr, 16) * 0.35);
    out += digits[v / 16];
    out += digits[v % 16];
  }
  return out;
}
std::string Trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r\n");
  return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

class Scene {
 public:
  explicit Scene(Value& root) : root_(root) { UpgradeSlots(root); }

  static bool Valid(const Value& root) {
    if (!root.Is(Value::Kind::kObject)) return false;
    for (int k = kLight; k <= kParticles; ++k) {
      const Value* list = root.Find(kLists[static_cast<size_t>(k)]);
      if (list == nullptr || list->Is(Value::Kind::kNull)) continue;
      if (!list->Is(Value::Kind::kArray)) return false;
      if (!std::all_of(list->array.begin(), list->array.end(), [](const Value& v) { return v.Is(Value::Kind::kObject); })) return false;
    }
    return true;
  }

  // ---- 部件 ----

  size_t Count(int kind) const {
    const Value* list = root_.Find(kLists[static_cast<size_t>(kind)]);
    return list != nullptr ? list->array.size() : 0;
  }
  Value* Part(int kind, int index) const {
    if (kind < kLight || kind > kParticles || index < 0 || static_cast<size_t>(index) >= Count(kind)) return nullptr;
    return &Find(root_, kLists[static_cast<size_t>(kind)])->array[static_cast<size_t>(index)];
  }
  int Append(int kind, Value part) {
    Value* list = Find(root_, kLists[static_cast<size_t>(kind)]);
    if (list == nullptr || !list->Is(Value::Kind::kArray)) list = &Set(root_, kLists[static_cast<size_t>(kind)], Array());
    list->array.push_back(std::move(part));
    return static_cast<int>(list->array.size()) - 1;
  }
  static double Item(const Value* part, const char* key, size_t index, double fallback) {
    const Value* v = part != nullptr ? part->Find(key) : nullptr;
    return v != nullptr && index < v->array.size() && v->array[index].Is(Value::Kind::kNumber) ? v->array[index].number : fallback;
  }
  // 改数组里的一个数；原来没有这个键时，其余的取 defaults
  static void SetItem(Value& part, const char* key, size_t index, double value, const std::vector<double>& defaults) {
    std::vector<double> all;
    for (size_t i = 0; i < defaults.size(); ++i) all.push_back(i == index ? value : Item(&part, key, i, defaults[i]));
    Set(part, key, Numbers(all));
  }

  bool Add(int kind, int& index, const std::string& preset) {
    Value o;
    if (kind == kLight) {
      o = Object({{"position", Numbers({0.5, -0.4, 60})}, {"size", Numbers({60, 0})}, {"color", String("#FFE2B0")}, {"intensity", Number(0.8)}});
    } else if (kind == kRing) {
      o = Object({{"position", Numbers({0.5, 0.5})}, {"size", Numbers({1.15, 2.2})}, {"tilt", Number(-2)}, {"width", Number(1.5)},
                  {"color", String("#E5C687")}, {"opacity", Numbers({0.5, 0.9})}});
    } else if (kind == kHalo) {
      o = Object({{"position", Numbers({0.5, 0.5})}, {"size", Numbers({1.3, 2.2})}, {"color", String("#9D8ED1")}, {"opacity", Number(0.5)}});
    } else if (kind == kSprite) {
      o = NewSprite();
    } else if (kind == kParticles) {
      o = Object({});
      if (!UseParticlePreset(o, preset.empty() ? "sparks" : preset)) return false;
    } else {
      return false;
    }
    index = Append(kind, std::move(o));
    return true;
  }

  // 悬在上边正中，慢慢自转
  int AddModel(const std::string& file, const std::string& name, bool refract, bool texture) {
    Value o = Object({{"file", String(file)}, {"position", Numbers({0.5, 0})}, {"offset", Numbers({0, -12})}, {"size", Number(36)},
                      {"rotation", Numbers({12, 0, 0})}, {"spin", Numbers({0, 40, 0})}});
    if (!name.empty()) Set(o, "name", String(name));
    if (refract) Set(o, "refract", Object());
    if (texture) Set(o, "texture", Object());
    return Append(kModel, std::move(o));
  }

  // 斜上方的一盏面光，高光落在边缘，不盖住文字。已有灯（隐藏的也算）时不加
  int AddMainLight(const std::string& name) {
    if (Count(kLight) > 0) return -1;
    // 只有环境光时亮度已经满了，不让出一些，灯光照不出明暗
    if (Value* a = FindObject(root_, "ambient"); a != nullptr && NumberOf(a, "intensity", 1) > 0.85) Set(*a, "intensity", Number(0.85));
    return Append(kLight, Object({{"name", String(name)}, {"position", Numbers({0.35, -2.5, 90})}, {"size", Numbers({320, 0})},
                                  {"color", String("#FFFFFF")}, {"intensity", Number(1)}}));
  }

  // 往右错开一点，免得和原来的完全重合
  int Duplicate(int kind, int index, const std::string& suffix) {
    const Value* source = Part(kind, index);
    if (source == nullptr) return -1;
    Value copy = *source;
    const std::string name = Trim(StringOf(&copy, "name"));
    if (!name.empty()) Set(copy, "name", String(name + suffix));
    if (kind == kParticles) Set(copy, "seed", Number(NumberOf(&copy, "seed", 1) + 1));
    if (kind == kParticles && StringOf(&copy, "from") == "edge") return Append(kind, std::move(copy));
    if (kind == kModel || kind == kSprite || kind == kParticles || (kind == kHalo && copy.Find("diameter") != nullptr)) {
      SetItem(copy, "offset", 0, Distance(Item(&copy, "offset", 0, 0) + 14), {0, 0});
    } else if (kind == kLight) {
      SetItem(copy, "position", 0, Ratio(Item(&copy, "position", 0, 0.5) + 0.06, -4, 5), {0.5, 0, 60});
    } else {
      SetItem(copy, "position", 0, Ratio(Item(&copy, "position", 0, 0.5) + 0.03, -1, 2), {0.5, 0.5});
    }
    return Append(kind, std::move(copy));
  }

  // 中心移到 (x, y)：相对它所跟随的矩形左上角，w、h 是矩形大小，y 向下，单位都是 dp。
  // 模型和光晕在矩形外时贴着最近的边、按固定距离离开，候选框变长变短都不会走样；在矩形里按比例。靠近正中时吸附过去
  static void Move(int kind, Value& part, double x, double y, double w, double h, double snap) {
    if (!(w > 0 && h > 0)) return;
    if (std::fabs(x - w / 2) < snap) x = w / 2;
    if (std::fabs(y - h / 2) < snap) y = h / 2;
    double u = x / w, v = y / h;
    if (kind == kLight) {
      Set(part, "position", Numbers({Ratio(u, -4, 5), Ratio(v, -4, 5), Item(&part, "position", 2, 60)}));
    } else if (kind == kRing) {
      Set(part, "position", Numbers({Ratio(u, -1, 2), Ratio(v, -1, 2)}));
    } else {
      u = Ratio(u, 0, 1), v = Ratio(v, 0, 1);
      Set(part, "position", Numbers({u, v}));
      const double dx = u > 0 && u < 1 ? 0 : Distance(x - u * w), dy = v > 0 && v < 1 ? 0 : Distance(y - v * h);
      if (dx == 0 && dy == 0) Remove(part, "offset");
      else Set(part, "offset", Numbers({dx, dy}));
    }
  }

  static void Center(int kind, Value& part, size_t axis) {
    SetItem(part, "position", axis, 0.5, kind == kLight ? std::vector<double>{0.5, 0.5, 60} : std::vector<double>{0.5, 0.5});
    if (part.Find("offset") == nullptr) return;
    SetItem(part, "offset", axis, 0, {0, 0});
    if (Item(&part, "offset", 0, 0) == 0 && Item(&part, "offset", 1, 0) == 0) Remove(part, "offset");
  }

  // 呼吸（pulse）或漂浮（motion）的默认值。灯光的摆幅是比例，其余是 dp
  static Value DefaultMove(int kind, const std::string& group) {
    if (group == "pulse") return Object({{"amount", Number(0.35)}, {"period", Number(3)}});
    return Object({{"amplitude", kind == kLight ? Numbers({0.15, 0.1}) : Numbers({0, 4})}, {"period", Number(3.5)}});
  }
  static void SetMove(int kind, Value& part, const std::string& group, bool on) {
    if (on == (FindObject(part, group) != nullptr)) return;
    if (on) Set(part, group, DefaultMove(kind, group));
    else Remove(part, group);
  }
  static void SetMoveNumber(int kind, Value& part, const std::string& group, const std::string& key, double value, int index) {
    SetMove(kind, part, group, true);
    Value& o = *FindObject(part, group);
    if ((key == "z" || key == "phase_z") && value == 0) {  // 不留旧版不认识的键
      Remove(o, key);
      return;
    }
    if (key == "period") value = std::clamp(value, 0.5, 600.0);
    if (index < 0) Set(o, key, Number(value));
    else SetItem(o, key.c_str(), static_cast<size_t>(index), value, {0, 0});
  }

  // ---- 前后 ----

  // 列表里的一行：一个部件，或者候选框（kNone）
  struct Row {
    int kind = kNone, index = 0;
    double z = 0;
  };
  static bool Layered(int kind) { return kind == kModel || kind == kRing || kind == kHalo || kind == kSprite || kind == kParticles; }
  static double Depth(int kind, const Value* part) {
    const bool back = StringOf(part, "layer") == "back";
    return NumberOf(part, "z", kind == kModel ? (back ? render::kModelBackDepth : render::kModelFrontDepth) : kind == kSprite || kind == kParticles ? render::kModelFrontDepth : kind == kRing ? render::kRingDepth : render::kHaloDepth);
  }
  // 与默认位置相同时不写 z，旧版也能打开
  static void SetDepth(int kind, Value& part, double z) {
    z = Round(std::clamp<double>(z, -render::kMaxDepth, render::kMaxDepth), 100);
    Remove(part, "z");
    if (kind == kModel) {
      Remove(part, "layer");
      if (z == render::kModelBackDepth) Set(part, "layer", String("back"));
    }
    if (z != Depth(kind, &part)) Set(part, "z", Number(z));
  }
  // 从后到前，候选框也占一行。深度相同时的先后与渲染器一致
  std::vector<Row> Rows() const {
    std::vector<Row> rows{Row{}};
    for (int k : {static_cast<int>(kHalo), static_cast<int>(kRing), static_cast<int>(kModel), static_cast<int>(kSprite), static_cast<int>(kParticles)}) {
      for (int i = 0; i < static_cast<int>(Count(k)); ++i) rows.push_back(Row{k, i, Depth(k, Part(k, i))});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.z < b.z; });
    return rows;
  }
  // 光环前后各占一段。两个光环之间只比中心，免得叠几次就用完范围
  static double Reach(const Row& a, const Row& b) {
    return (a.kind == kRing) == (b.kind == kRing) ? 0 : render::kRingReach;
  }
  // 完全在其他部件之前（side 为 1）或之后（-1）时的深度；已经是这样就保持原样
  double Extreme(const Row& me, int side) const {
    double z = 0;
    bool clear = true;
    for (const Row& r : Rows()) {
      if (r.kind == me.kind && r.index == me.index) continue;
      const double need = r.z * side + Reach(me, r);
      clear = clear && me.z * side > need;
      z = std::max(z, need + 1);
    }
    return clear ? me.z : z * side;
  }
  bool AtEnd(int kind, int index, int side) const {
    const Row me{kind, index, Depth(kind, Part(kind, index))};
    return Extreme(me, side) == me.z;
  }
  void ToEnd(int kind, int index, int side) {
    for (const bool spread : {true, false}) {
      const Row me{kind, index, Depth(kind, Part(kind, index))};
      const double z = Extreme(me, side);
      if (std::fabs(z) > render::kMaxDepth && spread) {
        Renumber(Rows());
        continue;
      }
      SetDepth(kind, *Part(kind, index), z);
      return;
    }
  }
  // 深度用到头了：保持先后，从候选框往两边重新排开
  void Renumber(const std::vector<Row>& rows) {
    const auto box = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.kind == kNone; });
    for (auto r = rows.begin(); r != rows.end(); ++r) {
      if (r != box) SetDepth(r->kind, *Part(r->kind, r->index), static_cast<double>(r - box) * 5);
    }
  }
  // 放到第 row 行，从最前面数，候选框也算一行。只在挤不进去时才推开旁边的
  void Place(int kind, int index, int row) {
    std::vector<Row> rows = Rows();
    rows.erase(std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.kind == kind && r.index == index; }));
    const int n = static_cast<int>(rows.size()), at = n - std::clamp(row, 0, n);
    if (at == 0 || at == n) {
      ToEnd(kind, index, at == 0 ? -1 : 1);
      return;
    }
    const double lo = rows[static_cast<size_t>(at) - 1].z, hi = rows[static_cast<size_t>(at)].z, gap = hi - lo;
    Row me{kind, index, (lo + hi) / 2};
    if (gap >= 2) me.z = std::round(me.z);
    const auto box = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.kind == kNone; });
    const int side = at > box - rows.begin() ? 1 : -1;
    const bool tight = gap < 0.2;
    if (tight) me.z = side > 0 ? lo + 1 : hi - 1;
    rows.insert(rows.begin() + at, me);
    double last = me.z;
    for (int i = at + side; tight && i >= 0 && i <= n; i += side) {
      double& z = rows[static_cast<size_t>(i)].z;
      if (z * side >= last * side + 1) break;
      last = z = last + side;
    }
    if (std::any_of(rows.begin(), rows.end(), [](const Row& r) { return std::fabs(r.z) > render::kMaxDepth; })) {
      Renumber(rows);
      return;
    }
    for (const Row& r : rows) {
      if (r.kind != kNone && Depth(r.kind, Part(r.kind, r.index)) != r.z) SetDepth(r.kind, *Part(r.kind, r.index), r.z);
    }
  }
  // 紧挨着 near 放，在它前面或后面。near 的种类为 kNone 即候选框。本来就挨着时不动
  void Beside(int kind, int index, std::pair<int, int> near, bool front) {
    std::vector<std::pair<int, int>> rows = Ordered();
    const std::pair<int, int> me{kind, index};
    const auto was = std::find(rows.begin(), rows.end(), me) - rows.begin();
    rows.erase(rows.begin() + was);
    const auto at = std::find(rows.begin(), rows.end(), near) - rows.begin() + (front ? 0 : 1);
    if (at != was) Place(kind, index, static_cast<int>(at));
  }
  // 从前到后，含候选框 (0, 0)
  std::vector<std::pair<int, int>> Ordered() const {
    std::vector<std::pair<int, int>> out;
    const std::vector<Row> rows = Rows();
    for (auto r = rows.rbegin(); r != rows.rend(); ++r) out.emplace_back(r->kind, r->index);
    return out;
  }
  // 在列表里挪一行；到了头但还被光环绕着时，再挪一次就完全离开
  void Step(int kind, int index, int side) {
    const std::vector<Row> rows = Rows();
    const int at = static_cast<int>(std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.kind == kind && r.index == index; }) - rows.begin());
    Place(kind, index, static_cast<int>(rows.size()) - 1 - at - side);
  }

  // 用到了旧版不认识的键或范围
  bool Deep() const {
    for (int k = kModel; k <= kHalo; ++k) {
      for (int i = 0; i < static_cast<int>(Count(k)); ++i) {
        const Value* p = Part(k, i);
        const Value* m = FindObject(p, "motion");
        if (p->Find("z") != nullptr || (m != nullptr && (m->Find("z") != nullptr || m->Find("phase_z") != nullptr ||
                                                         std::max(std::fabs(Item(m, "amplitude", 0, 0)), std::fabs(Item(m, "amplitude", 1, 0))) > 100))) {
          return true;
        }
      }
    }
    return false;
  }

  // 和它完全重合、看起来是一体的其他部件：同一条轨道上的线、刻度和流星，或者模型和它身后的光晕
  std::vector<std::pair<int, int>> Linked(int kind, int index) const {
    std::vector<std::pair<int, int>> same;
    if (kind != kModel && kind != kRing && kind != kHalo) return same;
    const bool ring = kind == kRing;
    auto key = [&](const Value* p) {
      const char* second = ring ? "size" : "offset";
      const double none = ring ? 1 : 0;
      return std::make_pair(StringOf(p, "anchor", "panel"),
                            std::array<double, 5>{Item(p, "position", 0, 0.5), Item(p, "position", 1, 0.5), Item(p, second, 0, none),
                                                  Item(p, second, 1, none), ring ? NumberOf(p, "tilt", 0) : 0});
    };
    const auto mine = key(Part(kind, index));
    bool model = false;
    for (int k = kModel; k <= kHalo; ++k) {
      if ((k == kRing) != ring) continue;
      for (int i = 0; i < static_cast<int>(Count(k)); ++i) {
        if (key(Part(k, i)) != mine) continue;
        model = model || k == kModel;
        if (k != kind || i != index) same.emplace_back(k, i);
      }
    }
    if (!ring && !model) same.clear();  // 几个光晕碰巧同心不算一体
    return same;
  }

  // ---- 底板 ----

  Value* Slot(const std::string& slot) const {
    Value* slots = FindObject(root_, "slots");
    return slots != nullptr ? FindObject(*slots, slot) : nullptr;
  }
  Value* Line(const std::string& slot) const {
    Value* s = Slot(slot);
    return s != nullptr ? FindObject(*s, "outline") : nullptr;
  }

  // 候选卡片和输入码底板先用半透明的中性灰，深浅配色下都看得出来；没有整块底板时它们就是底板，改成不透明
  void SetSlot(const std::string& slot, bool on) {
    Value* slots = FindObject(root_, "slots");
    if (slots == nullptr || on == (Slot(slot) != nullptr)) return;
    if (const Value* item = Slot("item"); on && slot == "pager" && item != nullptr) {
      const Value same = *item;   // 先和候选卡片一个样
      Set(*slots, slot, same);
    } else if (on) {
      const std::string name = FreeMaterial(slot);
      // 已有候选底板时，背景先用它的颜色
      const std::string back = Slot("item") != nullptr ? MainColor("item") : "#FCFCFD";
      Set(Materials(), name, slot == "panel" ? Object({{"base", String(back)}, {"roughness", Number(1)}})
                             : slot == "selected" ? Object({{"base", String("#808894")}, {"opacity", Number(StringOf(&root_, "colors") == "user" ? 1 : 0.3)}, {"roughness", Number(1)}})
                             : slot == "base" ? Object({{"base", String("#2A2B30")}, {"roughness", Number(0.45)}, {"thickness", Number(2)}})
                                             : Object({{"base", String("#808894")}, {"opacity", Number(0.16)}, {"roughness", Number(1)}}));
      Set(*FindObject(root_, "slots"), slot, Object({{"material", String(name)}}));
      if (slot == "base") Set(*Slot(slot), "sides", Numbers({4, 4, 4, 4})), Set(*Slot(slot), "align", String("outside")), Set(*Slot(slot), "fill", Bool(true));
      if (slot != "panel" && slot != "base" && slot != "selected") SetOutline(slot, 0.75, "#808894", 0.35);
    } else {
      Remove(*slots, slot);
    }
    if (Slot("panel") != nullptr) return;
    for (const char* s : {"item", "header"}) {
      if (Slot(s) != nullptr && NumberOf(Material(s), "opacity", 1) < 0.5) {
        if (Value* m = OwnMaterial(s)) Set(*m, "opacity", Number(1));
      }
    }
  }

  void SetOutline(const std::string& slot, double width, const std::string& color, double opacity) {
    if (Value* s = Slot(slot)) {
      Set(*s, "outline", Object({{"width", Number(width)}, {"opacity", Number(opacity)}, {"colors", Strings({color})}}));
    }
  }
  // 粗细为 0 即去掉描边；原来没有时补一条浅色的。分开设置过的，四边四角一起改
  void SetOutlineWidth(const std::string& slot, double width, bool keep) {
    Value* s = Slot(slot);
    if (s == nullptr) return;
    if (width <= 0 && !(keep && Line(slot) != nullptr)) {
      Remove(*s, "outline");
      return;
    }
    if (Line(slot) == nullptr) SetOutline(slot, width, "#A9B4C8", 0.8);
    Value& line = *Line(slot);
    Set(line, "width", Number(width));
    if (Value* part = FindObject(line, "segments")) {
      Set(*part, "sides", Numbers({width, width, width, width}));
      Set(*part, "corners", Numbers({width, width, width, width}));
    }
  }
  std::vector<std::string> OutlineColors(const std::string& slot) const {
    std::vector<std::string> out;
    const Value* line = Line(slot);
    const Value* colors = line != nullptr ? line->Find("colors") : nullptr;
    if (colors == nullptr) return out;
    for (const Value& c : colors->array) out.push_back(Opaque(c.string).empty() ? "#FFFFFF" : Opaque(c.string));
    return out;
  }

  static double EvenStop(size_t i, size_t count) { return count > 1 ? static_cast<double>(i) / static_cast<double>(count - 1) : 0.0; }
  std::vector<double> OutlineStops(const std::string& slot, size_t count) const {
    const Value* line = Line(slot);
    const Value* stops = line != nullptr ? line->Find("stops") : nullptr;
    std::vector<double> out;
    for (size_t i = 0; i < count; ++i) out.push_back(stops != nullptr && i < stops->array.size() ? stops->array[i].number : EvenStop(i, count));
    return out;
  }
  // 颜色连同位置整个换掉；均匀排开的不写位置，旧版也能用
  struct Ramp {
    std::vector<std::string> colors;
    std::vector<double> stops;   // 均匀排开时为空
  };
  static bool ReadRamp(const Value& op, Ramp& out) {
    if (const Value* c = op.Find("colors")) {
      for (const Value& v : c->array) out.colors.push_back(Opaque(v.string));
    }
    if (const Value* at = op.Find("stops")) {
      for (const Value& v : at->array) out.stops.push_back(v.number);
    }
    const size_t n = out.colors.size();
    if (n == 0 || n > 4 || (!out.stops.empty() && out.stops.size() != n)) return false;
    bool even = n == 1;
    if (n > 1) {
      even = true;
      for (size_t i = 0; i < out.stops.size(); ++i) {
        out.stops[i] = std::round(std::clamp(out.stops[i], 0.0, 1.0) * 1000.0) / 1000.0;
        if (i > 0 && out.stops[i] < out.stops[i - 1]) return false;
        even = even && std::fabs(out.stops[i] - EvenStop(i, n)) < 0.005;
      }
    }
    if (even) out.stops.clear();
    return std::none_of(out.colors.begin(), out.colors.end(), [](const std::string& c) { return c.empty(); });
  }
  static void WriteStops(Value& o, const Ramp& ramp) {
    if (ramp.stops.empty()) Remove(o, "stops");
    else Set(o, "stops", Numbers(ramp.stops));
  }
  bool SetRamp(const std::string& slot, const Ramp& ramp) {
    Value* line = Line(slot);
    if (line == nullptr) return false;
    Set(*line, "colors", Strings(ramp.colors));
    WriteStops(*line, ramp);
    return true;
  }
  // 填充：一种颜色是纯色；两种均匀排开的照旧版的写法存，旧版也能用
  bool SetFill(const std::string& slot, const Ramp& ramp) {
    Value* m = OwnMaterial(slot);
    if (m == nullptr) return false;
    if (ramp.colors.size() == 1) {
      Remove(*m, "gradient");
      SetMainColor(slot, ramp.colors[0]);
      return true;
    }
    if (FindObject(*m, "gradient") == nullptr) Set(*m, "gradient", Object({{"angle", Number(90)}}));
    for (const char* k : {"colors", "stops"}) Remove(*FindObject(*m, "gradient"), k);
    SetMainColor(slot, ramp.colors.front());
    SetGradientColor(slot, ramp.colors.back());
    if (ramp.colors.size() == 2 && ramp.stops.empty()) return true;
    Value& g = *FindObject(*Material(slot), "gradient");
    Set(g, "colors", Strings(ramp.colors));
    WriteStops(g, ramp);
    return true;
  }
  // 填充的全部颜色和位置；没有渐变时只有一个
  Ramp Fill(const std::string& slot) const {
    Ramp out;
    const Value* g = FindObject(static_cast<const Value*>(Material(slot)), "gradient");
    if (g == nullptr) return Ramp{{MainColor(slot)}, {0}};
    if (const Value* colors = g->Find("colors")) {
      for (const Value& c : colors->array) out.colors.push_back(Opaque(c.string).empty() ? "#FFFFFF" : Opaque(c.string));
    } else {
      std::string end = Opaque(StringOf(FindObject(g, "emission"), "color"));
      if (end.empty()) end = Opaque(StringOf(g, "base"));
      out.colors = {MainColor(slot), end.empty() ? MainColor(slot) : end};
    }
    const Value* stops = g->Find("stops");
    for (size_t i = 0; i < out.colors.size(); ++i) out.stops.push_back(stops != nullptr && i < stops->array.size() ? stops->array[i].number : EvenStop(i, out.colors.size()));
    return out;
  }
  // 改了首尾的颜色，多色渐变里的那一个跟着改
  static void SyncFill(Value& m, bool end, const std::string& hex) {
    Value* g = FindObject(m, "gradient");
    Value* colors = g != nullptr ? Find(*g, "colors") : nullptr;
    if (colors != nullptr && !colors->array.empty()) (end ? colors->array.back() : colors->array.front()) = String(hex);
  }

  // 四边四角分开设置。关掉时取最粗的一段作为统一粗细
  void SetSegmented(const std::string& slot, bool on) {
    Value* line = Line(slot);
    if (line == nullptr || on == (FindObject(*line, "segments") != nullptr)) return;
    if (on) {
      const double w = NumberOf(line, "width", 1);
      Set(*line, "segments", Object({{"sides", Numbers({w, w, w, w})}, {"corners", Numbers({w, w, w, w})}, {"spans", Numbers({0.8, 0.8, 0.8, 0.8})}}));
      return;
    }
    const double w = Thickest(*FindObject(*line, "segments"), 0);
    Remove(*line, "segments");
    if (w > 0) Set(*line, "width", Number(w));
    else Remove(*Slot(slot), "outline");
  }
  static double Thickest(const Value& segments, double fallback) {
    double w = fallback;
    for (const char* key : {"sides", "corners"}) {
      for (size_t i = 0; i < 4; ++i) w = std::max(w, Item(&segments, key, i, fallback));
    }
    return w;
  }
  void SetSegment(const std::string& slot, const std::string& group, int index, double value) {
    if (Line(slot) == nullptr) SetOutline(slot, 0, "#A9B4C8", 0.8);
    SetSegmented(slot, true);
    Value* line = Line(slot);
    Value* part = line != nullptr ? FindObject(*line, "segments") : nullptr;
    if (part == nullptr || index < 0 || index > 3) return;
    const bool span = group == "spans";
    const double w = span ? 0.8 : NumberOf(line, "width", 0);
    SetItem(*part, group.c_str(), static_cast<size_t>(index), std::clamp(value, 0.0, span ? 1.0 : 8.0), {w, w, w, w});
    // 旧版读不到分段，width 也留着最粗的那一段
    Set(*line, "width", Number(Thickest(*part, 0)));
  }

  // ---- 材质 ----

  Value& Materials() const {
    Value* m = FindObject(root_, "materials");
    return m != nullptr ? *m : Set(root_, "materials", Object());
  }
  std::string FreeMaterial(const std::string& slot) const {
    std::string name = slot;
    for (int n = 2; Materials().Find(name) != nullptr; ++n) name = slot + std::to_string(n);
    return name;
  }
  Value* Material(const std::string& slot) const {
    const Value* s = Slot(slot);
    Value* all = FindObject(root_, "materials");
    return s != nullptr && all != nullptr ? FindObject(*all, StringOf(s, "material")) : nullptr;
  }
  // 要改的材质；和别的部位共用时先分出一份，只影响这一处
  Value* OwnMaterial(const std::string& slot) const {
    const Value* shared = Material(slot);
    if (shared == nullptr) return nullptr;
    const std::string name = StringOf(Slot(slot), "material");
    const Value* slots = FindObject(root_, "slots");
    if (std::any_of(slots->object.begin(), slots->object.end(), [&](const auto& kv) { return kv.first != slot && StringOf(&kv.second, "material") == name; })) {
      const std::string own = FreeMaterial(slot);
      Value copy = *shared;
      Set(Materials(), own, std::move(copy));
      Set(*Slot(slot), "material", String(own));
    }
    return Material(slot);
  }
  static double MaterialDefault(std::string_view key) { return key == "opacity" ? 1 : key == "roughness" ? 0.5 : 0; }
  std::string GlowColor(const std::string& slot) const { return Opaque(StringOf(FindObject(Material(slot), "emission"), "color")); }
  std::string MainColor(const std::string& slot) const {
    std::string c = GlowColor(slot);
    if (c.empty()) c = Opaque(StringOf(Material(slot), "base"));
    return c.empty() ? "#FFFFFF" : c;
  }

  // 开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变
  void SetGlow(const std::string& slot, double intensity, bool keep = false) {
    Value* m = OwnMaterial(slot);
    if (m == nullptr) return;
    for (const bool end : {false, true}) {
      Value* o = end ? FindObject(*m, "gradient") : m;   // 改完底色再找：增删键会挪动后面的项
      if (o == nullptr) continue;
      if (Value* e = FindObject(*o, "emission")) {
        if (intensity > 0 || keep) {
          Set(*e, "intensity", Number(intensity));
        } else {
          const std::string color = StringOf(e, "color");
          Remove(*o, "emission");
          if (!color.empty()) Set(*o, "base", String(color));
        }
      } else if (const std::string hex = Opaque(StringOf(o, "base")); intensity > 0 && !hex.empty()) {
        Set(*o, "emission", Object({{"color", String(hex)}, {"intensity", Number(intensity)}}));
        Set(*o, "base", String(Darker(hex)));
      }
    }
  }
  // 发光的材质改光的颜色，底色压暗跟着
  void SetMainColor(const std::string& slot, const std::string& hex) {
    Value* m = OwnMaterial(slot);
    if (m == nullptr) return;
    Value* e = FindObject(*m, "emission");
    if (e != nullptr) Set(*e, "color", String(hex));
    Set(*m, "base", String(e != nullptr ? Darker(hex) : hex));
    SyncFill(*m, false, hex);
  }
  void SetGradientColor(const std::string& slot, const std::string& hex) {
    if (FindObject(Material(slot), "gradient") == nullptr) return;
    Value& m = *OwnMaterial(slot);
    Value& g = *FindObject(m, "gradient");
    const Value* glow = FindObject(m, "emission");
    if (glow != nullptr) {
      const Value* own = FindObject(&g, "emission");
      const double k = NumberOf(own != nullptr ? own : glow, "intensity", 1);
      Set(g, "emission", Object({{"color", String(hex)}, {"intensity", Number(k)}}));
    }
    Set(g, "base", String(glow != nullptr ? Darker(hex) : hex));
    SyncFill(m, true, hex);
  }
  // 另一端先用 color 压暗的颜色
  void SetGradient(const std::string& slot, bool on, const std::string& color) {
    if (on == (FindObject(Material(slot), "gradient") != nullptr)) return;
    Value* m = OwnMaterial(slot);
    if (m == nullptr) return;
    if (!on) {
      Remove(*m, "gradient");
      return;
    }
    Set(*m, "gradient", Object({{"base", String(Darker(color))}, {"angle", Number(90)}}));
    SetGradientColor(slot, Darker(color));
  }

  bool SetEffect(const std::string& slot, const std::string& name, bool on) {
    if (Slot(slot) == nullptr || OwnMaterial(slot) == nullptr) return false;
    if (on == HasEffect(Slot(slot), Material(slot), name)) return true;
    if (name == "glow") SetGlow(slot, on ? 1 : 0);
    else if (name == "gradient") SetGradient(slot, on, MainColor(slot));
    else if (name == "outline" && on) SetOutline(slot, 1, "#A9B4C8", 0.8);
    else return SetPlainEffect(*Slot(slot), *Material(slot), name, on);
    return true;
  }

  // ---- 整个场景 ----

  void SetAmbient(const char* key, Value v) {
    Value* a = FindObject(root_, "ambient");
    if (a == nullptr) a = &Set(root_, "ambient", Object({{"color", String("#FFFFFF")}, {"intensity", Number(0)}}));
    Set(*a, key, std::move(v));
  }

  Value View() const;

 private:
  Value& root_;
};

// 界面要显示的取值，没写的按引擎的默认值补上
Value Scene::View() const {
  const std::string colors = StringOf(&root_, "colors");
  const Value* ambient = FindObject(root_, "ambient");
  const std::string light = Opaque(StringOf(ambient, "color"));
  Value slots = Object();
  bool segmented = false;
  for (const char* key : kSlots) {
    const Value* s = Slot(key);
    if (s == nullptr) continue;
    Value o = Object({{"elevation", Number(NumberOf(s, "elevation", 0))}, {"lift", Number(NumberOf(s, "lift", 0))}, {"pager", Bool(FlagOf(s, "pager"))}, {"fill", Bool(FlagOf(s, "fill"))}, {"corner", Number(NumberOf(s, "corner", -1))}, {"align", String(StringOf(s, "align", "inside"))}, {"sides", Numbers({Item(s, "sides", 0, 0), Item(s, "sides", 1, 0), Item(s, "sides", 2, 0), Item(s, "sides", 3, 0)})}, {"chamfer", Bool(StringOf(s, "shape") == "chamfer")}});
    if (const std::vector<std::string> c = OutlineColors(key); !c.empty()) {
      const Value* line = Line(key);
      const Value* part = FindObject(line, "segments");
      segmented = segmented || part != nullptr;
      const double w = NumberOf(line, "width", 1);
      Value v = Object({{"width", Number(w)}, {"align", String(StringOf(line, "align", "inside"))}, {"opacity", Number(NumberOf(line, "opacity", 1))}, {"angle", Number(NumberOf(line, "angle", 0))},
                        {"speed", Number(NumberOf(line, "speed", 0))}, {"bloom", Number(NumberOf(line, "bloom", 0))}, {"colors", Strings(c)}, {"stops", Numbers(OutlineStops(key, c.size()))},
                        {"gradient", Bool(std::any_of(c.begin(), c.end(), [&](const std::string& x) { return Upper(x) != Upper(c[0]); }))},
                        {"segmented", Bool(part != nullptr)}, {"round", Bool(StringOf(part, "caps") == "round")}});
      for (const char* group : {"sides", "corners", "spans"}) {
        const double none = std::string_view(group) == "spans" ? 0.8 : w;
        Set(v, group, Numbers({Item(part, group, 0, none), Item(part, group, 1, none), Item(part, group, 2, none), Item(part, group, 3, none)}));
      }
      Set(o, "outline", std::move(v));
    }
    if (const Value* m = Material(key)) {
      Value v = Object({{"color", String(MainColor(key))}, {"glow", Number(FindObject(m, "emission") != nullptr ? NumberOf(FindObject(m, "emission"), "intensity", 1) : 0)}});
      if (!GlowColor(key).empty()) Set(v, "glow_color", String(GlowColor(key)));
      for (const char* n : {"opacity", "roughness", "thickness", "grain", "metal", "reflect"}) Set(v, n, Number(NumberOf(m, n, MaterialDefault(n))));
      if (const Value* g = FindObject(m, "gradient")) {
        const Ramp fill = Fill(key);
        Set(v, "gradient", Object({{"color", String(fill.colors.back())}, {"angle", Number(NumberOf(g, "angle", 0))}, {"colors", Strings(fill.colors)}, {"stops", Numbers(fill.stops)}}));
      }
      const Value* lit = m->Find("lit");
      Set(v, "lit", Bool(lit == nullptr || lit->boolean));
      if (const Value* d = FindObject(m, "dots")) {
        Set(v, "dots", Object({{"shape", String(StringOf(d, "shape", "dot"))}, {"layer", String(StringOf(d, "layer", "back"))}, {"color", String(StringOf(d, "color"))}, {"spacing", Number(NumberOf(d, "spacing", 12))}, {"radius", Number(NumberOf(d, "radius", 0.75))}, {"strength", Number(NumberOf(d, "strength", 0.05))}}));
      }
      Set(o, "material", std::move(v));
      Set(o, "effects", EffectsOf(s, m));
    }
    if (Value shadow = ShadowView(s); shadow.Is(Value::Kind::kObject)) Set(o, "shadow", std::move(shadow));
    if (Value glass = GlassView(s); glass.Is(Value::Kind::kObject)) Set(o, "glass", std::move(glass));
    Set(slots, key, std::move(o));
  }
  Value parts = Array();
  for (int k = kLight; k <= kParticles; ++k) {
    for (int i = 0; i < static_cast<int>(Count(k)); ++i) {
      const Value* p = Part(k, i);
      Value linked = Array();
      for (const auto& [lk, li] : Linked(k, i)) linked.array.push_back(Numbers({static_cast<double>(lk), static_cast<double>(li)}));
      Value o = Object({{"kind", Number(k)}, {"index", Number(i)}, {"name", String(Trim(StringOf(p, "name")))}, {"hidden", Bool(FlagOf(p, "hidden"))}, {"group", String(GroupOf(p))},
                                    {"sparse", Bool(k == kRing && (NumberOf(p, "ticks", 0) > 0 || NumberOf(p, "arc", 360) < 360 || FlagOf(p, "trail")))},
                                    {"linked", std::move(linked)}});
      if (Layered(k)) {
        Set(o, "z", Number(Depth(k, p)));
        Set(o, "frontmost", Bool(AtEnd(k, i, 1)));
        Set(o, "backmost", Bool(AtEnd(k, i, -1)));
      }
      parts.array.push_back(std::move(o));
    }
  }
  // 从前到后；[0, 0] 是候选框
  Value layers = Array();
  const std::vector<Row> rows = Rows();
  for (auto r = rows.rbegin(); r != rows.rend(); ++r) layers.array.push_back(Numbers({static_cast<double>(r->kind), static_cast<double>(r->index)}));
  return Object({{"name", String(Trim(StringOf(&root_, "name")))}, {"follows_user", Bool(colors == "user")}, {"template", String(StringOf(&root_, "template"))},
                 {"ambient_color", String(light.empty() ? "#FFFFFF" : light)}, {"ambient", Number(ambient != nullptr ? NumberOf(ambient, "intensity", 1) : 0)},
                 {"glare", Number(NumberOf(&root_, "glare", 0))}, {"environment", EnvironmentView(root_)}, {"contact", Number(NumberOf(&root_, "contact", 0))}, {"lit", Bool(Count(kLight) > 0)}, {"part_lit", Bool(HasPartLight(root_))}, {"layout", LayoutView(root_)},
                 {"transitions", TransitionsView(root_)}, {"pour", PourView(root_)},
                 {"slots", std::move(slots)}, {"parts", std::move(parts)}, {"layers", std::move(layers)}, {"outline", OutlineView(root_, Ordered())}, {"files", FilesOf(root_)},
                 // 用到了旧版不认识的键
                 {"traced", Bool(Traced(root_))},
                 {"needs", String(NeedsLightProps(root_) || NeedsRefraction(root_) ? kLightPropsSince : NeedsPartProps(root_) ? kPartPropsSince : NeedsSurroundings(root_) ? kSurroundingsSince : NeedsRecentScene(root_) ? kRecentSceneSince : (segmented || Deep() ? kStrokesSince : ""))}});
}

Value Error(std::string_view what) { return Object({{"error", String(what)}}); }

using Edit = std::function<bool(Scene&, Value& root, const Value& op, std::pair<int, int>& added)>;

const std::map<std::string, Edit, std::less<>>& Edits() {
  static const auto* table = [] {
    auto* t = new std::map<std::string, Edit, std::less<>>();
    auto part = [](const Value& op) {
      const Value* p = op.Find("part");
      return std::pair<int, int>{static_cast<int>(Scene::Item(&op, "part", 0, 0)), p != nullptr && p->array.size() > 1 ? static_cast<int>(p->array[1].number) : -1};
    };
    auto num = [](const Value& op, const char* key = "value") { return NumberOf(&op, key, 0); };
    auto index = [](const Value& op) { return static_cast<int>(NumberOf(&op, "index", -1)); };
    auto on = [](const Value& op) { return FlagOf(&op, "on"); };
    auto text = [](const Value& op, const char* key) { return StringOf(&op, key); };

    // 改一个部件
    auto on_part = [t, part](const char* name, std::function<bool(int kind, Value& p, const Value& op)> f) {
      (*t)[name] = [part, f](Scene& s, Value&, const Value& op, auto&) {
        const auto [kind, i] = part(op);
        Value* p = s.Part(kind, i);
        return p != nullptr && f(kind, *p, op);
      };
    };
    on_part("part.set", [text](int, Value& p, const Value& op) {
      const std::string key = text(op, "key");
      const Value* v = op.Find("value");
      if (key.empty()) return false;
      if (v == nullptr || v->Is(Value::Kind::kNull) || (v->Is(Value::Kind::kBool) && !v->boolean)) Remove(p, key);
      else Set(p, key, *v);
      return true;
    });
    on_part("part.set_item", [text, num, index](int, Value& p, const Value& op) {
      std::vector<double> defaults;
      if (const Value* d = op.Find("defaults")) {
        for (const Value& v : d->array) defaults.push_back(v.number);
      }
      const int i = index(op);
      if (text(op, "key").empty() || i < 0 || static_cast<size_t>(i) >= defaults.size()) return false;
      Scene::SetItem(p, text(op, "key").c_str(), static_cast<size_t>(i), num(op), defaults);
      return true;
    });
    on_part("part.put", PutPart);
    on_part("part.preset", [text](int kind, Value& p, const Value& op) { return kind == kParticles && UseParticlePreset(p, text(op, "preset")); });
    (*t)["scene.put"] = [](Scene&, Value& root, const Value& op, auto&) { return PutScene(root, op); };
    on_part("part.move", [num](int kind, Value& p, const Value& op) {
      Scene::Move(kind, p, num(op, "x"), num(op, "y"), num(op, "w"), num(op, "h"), NumberOf(&op, "snap", 3));
      return true;
    });
    on_part("part.center", [num](int kind, Value& p, const Value& op) {
      Scene::Center(kind, p, num(op, "axis") > 0 ? 1 : 0);
      return true;
    });
    auto moves = [text](const Value& op) { return text(op, "group") == "pulse" || text(op, "group") == "motion"; };
    on_part("part.animate", [text, on, moves](int kind, Value& p, const Value& op) {
      if (!moves(op) || kind == kParticles) return false;
      Scene::SetMove(kind, p, text(op, "group"), on(op));
      return true;
    });
    on_part("part.animate_number", [text, num, index, moves](int kind, Value& p, const Value& op) {
      if (!moves(op) || kind == kParticles || text(op, "key").empty() || index(op) > 1) return false;
      Scene::SetMoveNumber(kind, p, text(op, "group"), text(op, "key"), num(op), index(op));
      return true;
    });
    on_part("part.light", [on](int kind, Value& p, const Value& op) { return SetPartLight(kind, p, on(op)); });
    on_part("part.light_color", [text](int kind, Value& p, const Value& op) { return SetPartLightColor(kind, p, text(op, "color")); });
    on_part("part.light_number", [text, num](int kind, Value& p, const Value& op) { return SetPartLightNumber(kind, p, text(op, "key"), num(op)); });
    on_part("part.light_pulse", [on](int kind, Value& p, const Value& op) { return SetPartLightPulse(kind, p, on(op)); });
    on_part("part.light_pulse_number", [text, num](int kind, Value& p, const Value& op) { return SetPartLightPulseNumber(kind, p, text(op, "key"), num(op)); });
    on_part("part.depth", [num](int kind, Value& p, const Value& op) {
      if (!Scene::Layered(kind)) return false;
      Scene::SetDepth(kind, p, num(op));
      return true;
    });
    (*t)["part.arrange"] = [part, text](Scene& s, Value&, const Value& op, auto&) {
      const auto [kind, i] = part(op);
      const std::string to = text(op, "to");
      if (!Scene::Layered(kind) || s.Part(kind, i) == nullptr) return false;
      if (to == "front" || to == "back") s.ToEnd(kind, i, to == "front" ? 1 : -1);
      else if (to == "forward" || to == "backward") s.Step(kind, i, to == "forward" ? 1 : -1);
      else return false;
      return true;
    };
    (*t)["part.place"] = [part, num](Scene& s, Value&, const Value& op, auto&) {
      const auto [kind, i] = part(op);
      if (!Scene::Layered(kind) || s.Part(kind, i) == nullptr) return false;
      s.Place(kind, i, static_cast<int>(num(op, "row")));
      return true;
    };
    // 分组。near 和 side 一起写时顺带挪到那个部件（或候选框）的前面或后面，灯光没有前后
    auto near = [](const Value& op) { return std::pair<int, int>{static_cast<int>(Scene::Item(&op, "near", 0, -1)), static_cast<int>(Scene::Item(&op, "near", 1, 0))}; };
    auto reachable = [](const Scene& s, std::pair<int, int> n) { return n == std::pair<int, int>{kNone, 0} || (Scene::Layered(n.first) && s.Part(n.first, n.second) != nullptr); };
    (*t)["part.group"] = [part, text, near, reachable](Scene& s, Value& root, const Value& op, auto&) {
      const std::pair<int, int> me = part(op), by = near(op);
      const std::string name = Trim(text(op, "group"));
      if (s.Part(me.first, me.second) == nullptr || (!name.empty() && !HasGroup(root, name) && !AddGroup(root, name))) return false;
      if (Value* p = s.Part(me.first, me.second); name.empty()) Remove(*p, "group");
      else Set(*p, "group", String(name));
      if (Scene::Layered(me.first) && me != by && reachable(s, by)) s.Beside(me.first, me.second, by, text(op, "side") != "back");
      return true;
    };
    (*t)["group.add"] = [text](Scene&, Value& root, const Value& op, auto&) { return AddGroup(root, Trim(text(op, "group"))); };
    (*t)["group.rename"] = [text](Scene&, Value& root, const Value& op, auto&) { return RenameGroup(root, text(op, "group"), Trim(text(op, "to"))); };
    (*t)["group.remove"] = [text](Scene&, Value& root, const Value& op, auto&) { return RemoveGroup(root, text(op, "group"), FlagOf(&op, "parts")); };
    (*t)["part.add"] = [num, text](Scene& s, Value&, const Value& op, auto& added) {
      added.first = static_cast<int>(num(op, "kind"));
      return s.Add(added.first, added.second, text(op, "preset"));
    };
    (*t)["part.add_model"] = [text](Scene& s, Value&, const Value& op, auto& added) {
      if (text(op, "file").empty()) return false;
      added = {kModel, s.AddModel(text(op, "file"), text(op, "name"), FlagOf(&op, "refract"), FlagOf(&op, "texture"))};
      return true;
    };
    (*t)["part.duplicate"] = [part, text](Scene& s, Value&, const Value& op, auto& added) {
      const auto [kind, i] = part(op);
      added = {kind, s.Duplicate(kind, i, text(op, "suffix"))};
      return added.second >= 0;
    };
    (*t)["part.delete"] = [part](Scene& s, Value& root, const Value& op, auto&) {
      const auto [kind, i] = part(op);
      if (s.Part(kind, i) == nullptr) return false;
      auto& list = Find(root, kLists[static_cast<size_t>(kind)])->array;
      list.erase(list.begin() + i);
      return true;
    };
    // 已经有灯时什么也不做，不算出错
    (*t)["main_light"] = [text](Scene& s, Value&, const Value& op, auto& added) {
      const int i = s.AddMainLight(text(op, "name"));
      if (i >= 0) added = {kLight, i};
      return true;
    };

    // 改一块底板
    auto on_slot = [t, text](const char* name, std::function<bool(Scene& s, const std::string& slot, const Value& op)> f) {
      (*t)[name] = [text, f](Scene& s, Value&, const Value& op, auto&) {
        const std::string slot = text(op, "slot");
        return std::any_of(kSlots.begin(), kSlots.end(), [&](const char* k) { return slot == k; }) && f(s, slot, op);
      };
    };
    on_slot("slot.enable", [on](Scene& s, const std::string& slot, const Value& op) {
      s.SetSlot(slot, on(op));
      return true;
    });
    on_slot("slot.number", [text, num](Scene& s, const std::string& slot, const Value& op) {
      Value* o = s.Slot(slot);
      const std::string key = text(op, "key");
      if (o == nullptr) return false;
      if (key != "elevation" && key != "lift") return false;
      if (num(op) == 0 && !Keeps(op, *o, key)) Remove(*o, key);
      else Set(*o, key, Number(num(op)));
      return true;
    });
    on_slot("slot.put", [](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && PutSlot(*s.Slot(slot), op); });
    on_slot("slot.glass", [text, num](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && SetGlassNumber(*s.Slot(slot), text(op, "key"), num(op)); });
    on_slot("slot.glass_color", [text](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && SetGlassColor(*s.Slot(slot), text(op, "color")); });
    // 投影自己指定颜色和远近，不看灯光；关掉时换回按高度算的
    on_slot("slot.shadow", [on](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && SetOwnShadow(*s.Slot(slot), on(op)); });
    on_slot("slot.shadow_number", [text, num](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && SetShadowNumber(*s.Slot(slot), text(op, "key"), num(op)); });
    on_slot("slot.shadow_color", [text](Scene& s, const std::string& slot, const Value& op) { return s.Slot(slot) != nullptr && SetShadowColor(*s.Slot(slot), text(op, "color")); });
    // 加上或移除一种效果，加上时用一套看得出来的初值
    on_slot("effect", [text, on](Scene& s, const std::string& slot, const Value& op) { return s.SetEffect(slot, text(op, "name"), on(op)); });
    on_slot("slot.side", [num, index](Scene& s, const std::string& slot, const Value& op) {
      Value* o = s.Slot(slot);
      if (o == nullptr || slot != "base" || index(op) < 0 || index(op) > 3) return false;
      Scene::SetItem(*o, "sides", static_cast<size_t>(index(op)), std::clamp(num(op), 0.0, 24.0), {0, 0, 0, 0});
      return true;
    });
    // 描边方式：实体边框写在底板上，线条写在描边里
    auto align = [text](Value* o, const Value& op) {
      const std::string v = text(op, "value");
      if (o == nullptr || (v != "inside" && v != "center" && v != "outside")) return false;
      if (v == "inside") Remove(*o, "align");
      else Set(*o, "align", String(v));
      return true;
    };
    on_slot("slot.align", [align](Scene& s, const std::string& slot, const Value& op) { return slot == "base" && align(s.Slot(slot), op); });
    on_slot("outline.align", [align](Scene& s, const std::string& slot, const Value& op) { return align(s.Line(slot), op); });
    // 实体边框的开关：pager 右边加宽，把翻页箭头包进去；fill 填满候选卡片之间的缝
    for (const char* key : {"pager", "fill"}) {
      on_slot((std::string("slot.") + key).c_str(), [on, key](Scene& s, const std::string& slot, const Value& op) {
        Value* o = s.Slot(slot);
        if (o == nullptr || slot != "base") return false;
        if (on(op)) Set(*o, key, Bool(true));
        else Remove(*o, key);
        return true;
      });
    }
    // 实体边框外沿的圆角或切角，负数为按粗细自动
    on_slot("slot.corner", [num](Scene& s, const std::string& slot, const Value& op) {
      Value* o = s.Slot(slot);
      if (o == nullptr || slot != "base") return false;
      if (num(op) < 0) Remove(*o, "corner");
      else Set(*o, "corner", Number(std::min(num(op), 40.0)));
      return true;
    });
    on_slot("slot.chamfer", [on](Scene& s, const std::string& slot, const Value& op) {
      Value* o = s.Slot(slot);
      if (o == nullptr) return false;
      if (on(op)) Set(*o, "shape", String("chamfer"));
      else Remove(*o, "shape");
      return true;
    });
    on_slot("outline.width", [num](Scene& s, const std::string& slot, const Value& op) {
      s.SetOutlineWidth(slot, std::clamp(num(op), 0.0, 8.0), FlagOf(&op, "keep"));
      return true;
    });
    on_slot("outline.number", [text, num](Scene& s, const std::string& slot, const Value& op) {
      Value* line = s.Line(slot);
      const std::string key = text(op, "key");
      if (line == nullptr || (key != "opacity" && key != "angle" && key != "speed" && key != "bloom")) return false;
      if (key == "bloom") {
        const double v = std::round(std::clamp(num(op), 0.0, 8.0) * 100.0) / 100.0;
        if (v <= 0) Remove(*line, "bloom");
        else Set(*line, "bloom", Number(v));
        return true;
      }
      Set(*line, key, Number(key == "opacity" ? std::clamp(num(op), 0.0, 1.0) : std::clamp(num(op), -360.0, 360.0)));
      return true;
    });
    // 改渐变的一端，中间的颜色不动；两端相同且中间没有别的颜色时并成一种
    on_slot("outline.color", [text](Scene& s, const std::string& slot, const Value& op) {
      std::vector<std::string> all = s.OutlineColors(slot);
      const std::string hex = Opaque(text(op, "color"));
      if (all.empty() || hex.empty()) return false;
      if (all.size() == 1) all.push_back(all[0]);
      all[FlagOf(&op, "end") ? all.size() - 1 : 0] = hex;
      if (all.size() == 2 && Upper(all[0]) == Upper(all[1])) all.pop_back();
      Set(*s.Line(slot), "colors", Strings(all));
      if (all.size() == 1) Remove(*s.Line(slot), "stops");
      return true;
    });
    on_slot("outline.middle", [](Scene& s, const std::string& slot, const Value& op) {
      const std::vector<std::string> old = s.OutlineColors(slot);
      const Value* middle = op.Find("colors");
      if (old.empty() || middle == nullptr) return false;
      std::vector<std::string> all{old.front()};
      for (size_t i = 0; i < std::min<size_t>(2, middle->array.size()); ++i) all.push_back(Opaque(middle->array[i].string));
      all.push_back(old.back());
      if (std::any_of(all.begin(), all.end(), [](const std::string& c) { return c.empty(); })) return false;
      Set(*s.Line(slot), "colors", Strings(all));
      if (all.size() != old.size()) Remove(*s.Line(slot), "stops");
      return true;
    });
    on_slot("outline.ramp", [](Scene& s, const std::string& slot, const Value& op) {
      Scene::Ramp ramp;
      return Scene::ReadRamp(op, ramp) && s.SetRamp(slot, ramp);
    });
    on_slot("material.ramp", [](Scene& s, const std::string& slot, const Value& op) {
      Scene::Ramp ramp;
      return Scene::ReadRamp(op, ramp) && s.SetFill(slot, ramp);
    });
    on_slot("outline.segmented", [on](Scene& s, const std::string& slot, const Value& op) {
      s.SetSegmented(slot, on(op));
      return true;
    });
    on_slot("outline.segment", [text, num, index](Scene& s, const std::string& slot, const Value& op) {
      const std::string group = text(op, "group");
      if (s.Slot(slot) == nullptr || std::none_of(kSides.begin(), kSides.end() - 1, [&](const char* k) { return group == k; })) return false;
      s.SetSegment(slot, group, index(op), num(op));
      return true;
    });
    // 只留左侧一段短竖条，颜色照旧
    on_slot("outline.left_bar", [](Scene& s, const std::string& slot, const Value&) {
      if (s.Slot(slot) == nullptr) return false;
      if (s.Line(slot) == nullptr) s.SetOutline(slot, kLeftBar.width, "#0F6CBD", 1);
      Set(*s.Line(slot), "width", Number(kLeftBar.width));
      Set(*s.Line(slot), "segments", Object({{"sides", Numbers({0, 0, 0, kLeftBar.width})}, {"corners", Numbers({0, 0, 0, 0})},
                                             {"spans", Numbers({0.8, 0.8, 0.8, kLeftBar.span})}, {"caps", String("round")}}));
      return true;
    });
    on_slot("outline.round", [on](Scene& s, const std::string& slot, const Value& op) {
      s.SetSegmented(slot, true);
      Value* line = s.Line(slot);
      if (line == nullptr) return false;
      if (on(op)) Set(*FindObject(*line, "segments"), "caps", String("round"));
      else Remove(*FindObject(*line, "segments"), "caps");
      return true;
    });

    // 改一块底板的材质
    auto on_material = [on_slot](const char* name, std::function<bool(Scene& s, const std::string& slot, Value& m, const Value& op)> f) {
      on_slot(name, [f](Scene& s, const std::string& slot, const Value& op) {
        Value* m = s.OwnMaterial(slot);
        return m != nullptr && f(s, slot, *m, op);
      });
    };
    on_material("material.number", [text, num](Scene&, const std::string&, Value& m, const Value& op) {
      const std::string key = text(op, "key");
      if (key != "opacity" && key != "roughness" && key != "thickness" && key != "grain" && key != "metal" && key != "reflect") return false;
      if (key == "reflect") {
        const double v = std::clamp(num(op), 0.0, 1.0);
        if (v > 0 || Keeps(op, m, key)) Set(m, key, Number(v));
        else Remove(m, key);
        return true;
      }
      Set(m, key, Number(num(op)));
      return true;
    });
    on_material("material.glow", [num](Scene& s, const std::string& slot, Value&, const Value& op) {
      s.SetGlow(slot, num(op), FlagOf(&op, "keep"));
      return true;
    });
    on_material("material.color", [text](Scene& s, const std::string& slot, Value&, const Value& op) {
      const std::string hex = Opaque(text(op, "color"));
      if (!hex.empty()) s.SetMainColor(slot, hex);
      return !hex.empty();
    });
    on_material("material.glow_color", [text](Scene&, const std::string&, Value& m, const Value& op) {
      Value* e = FindObject(m, "emission");
      const std::string hex = Opaque(text(op, "color"));
      if (e != nullptr && !hex.empty()) Set(*e, "color", String(hex)), Scene::SyncFill(m, false, hex);
      return e != nullptr && !hex.empty();
    });
    on_material("material.gradient", [text, on](Scene& s, const std::string& slot, Value&, const Value& op) {
      const std::string hex = Opaque(text(op, "color"));
      s.SetGradient(slot, on(op), hex.empty() ? s.MainColor(slot) : hex);
      return true;
    });
    on_material("material.gradient_color", [text](Scene& s, const std::string& slot, Value&, const Value& op) {
      const std::string hex = Opaque(text(op, "color"));
      if (!hex.empty()) s.SetGradientColor(slot, hex);
      return !hex.empty();
    });
    on_material("material.gradient_angle", [num](Scene&, const std::string&, Value& m, const Value& op) {
      Value* g = FindObject(m, "gradient");
      if (g != nullptr) Set(*g, "angle", Number(std::clamp(num(op), -360.0, 360.0)));
      return g != nullptr;
    });
    on_material("material.dots", [on](Scene&, const std::string&, Value& m, const Value& op) {
      if (on(op) == (FindObject(m, "dots") != nullptr)) return true;
      if (on(op)) Set(m, "dots", Object({{"spacing", Number(12)}, {"radius", Number(1)}, {"strength", Number(0.15)}}));
      else Remove(m, "dots");
      return true;
    });
    on_material("material.lit", [on](Scene&, const std::string&, Value& m, const Value& op) { return SetLit(m, on(op)); });
    on_part("part.lit", [on](int kind, Value& p, const Value& op) { return kind == kModel && SetLit(p, on(op)); });
    on_material("material.texture", [text](Scene&, const std::string&, Value& m, const Value& op) { return SetTexture(m, text(op, "shape")); });
    on_material("material.texture_layer", [text](Scene&, const std::string&, Value& m, const Value& op) { return SetTextureLayer(m, text(op, "layer")); });
    // 纹理的颜色，空为不着色
    on_material("material.dots_color", [text](Scene&, const std::string&, Value& m, const Value& op) {
      Value* d = FindObject(m, "dots");
      const std::string hex = Opaque(text(op, "color"));
      if (d == nullptr || (hex.empty() && !text(op, "color").empty())) return false;
      if (hex.empty()) Remove(*d, "color");
      else Set(*d, "color", String(hex));
      return true;
    });
    on_material("material.map", [](Scene&, const std::string&, Value& m, const Value& op) { return SetMaterialMap(m, op); });
    on_material("material.dots_number", [text, num](Scene&, const std::string&, Value& m, const Value& op) {
      Value* d = FindObject(m, "dots");
      if (d != nullptr) Set(*d, text(op, "key"), Number(num(op)));
      return d != nullptr;
    });

    // 整个场景
    (*t)["files.rename"] = [text](Scene&, Value& root, const Value& op, auto&) { return RenameFile(root, text(op, "from"), text(op, "to")); };
    (*t)["name"] = [text](Scene&, Value& root, const Value& op, auto&) {
      Set(root, "name", String(text(op, "name")));
      return true;
    };
    (*t)["template"] = [text](Scene&, Value& root, const Value& op, auto&) {
      if (text(op, "template").empty()) Remove(root, "template");
      else Set(root, "template", String(text(op, "template")));
      return true;
    };
    (*t)["ambient"] = [num](Scene& s, Value&, const Value& op, auto&) {
      s.SetAmbient("intensity", Number(std::clamp(num(op), 0.0, 4.0)));
      return true;
    };
    (*t)["ambient_color"] = [text](Scene& s, Value&, const Value& op, auto&) {
      const std::string hex = Opaque(text(op, "color"));
      if (!hex.empty()) s.SetAmbient("color", String(hex));
      return !hex.empty();
    };
    (*t)["glare"] = [num](Scene&, Value& root, const Value& op, auto&) {
      const double v = std::clamp(num(op), 0.0, 1.0);
      if (v > 0) Set(root, "glare", Number(v));
      else Remove(root, "glare");
      return true;
    };
    (*t)["contact"] = [num](Scene&, Value& root, const Value& op, auto&) {
      const double v = std::clamp(num(op), 0.0, 1.0);
      if (v > 0) Set(root, "contact", Number(v));
      else Remove(root, "contact");
      return true;
    };
    (*t)["environment"] = [text, num](Scene&, Value& root, const Value& op, auto&) { return SetEnvironmentNumber(root, text(op, "key"), num(op)); };
    (*t)["environment_color"] = [text](Scene&, Value& root, const Value& op, auto&) { return SetEnvironmentColor(root, text(op, "key"), text(op, "color")); };
    (*t)["layout"] = [text, num](Scene&, Value& root, const Value& op, auto&) {
      return SetLayoutNumber(root, text(op, "key"), num(op));
    };
    (*t)["select.style"] = [text](Scene&, Value& root, const Value& op, auto&) { return SetSelectStyle(root, text(op, "style")); };
    (*t)["select.feel"] = [text](Scene&, Value& root, const Value& op, auto&) { return SetSelectFeel(root, text(op, "feel")); };
    (*t)["select.number"] = [text, num](Scene&, Value& root, const Value& op, auto&) { return SetSelectNumber(root, text(op, "key"), num(op)); };
    (*t)["select.pulse"] = [text, num](Scene&, Value& root, const Value& op, auto&) { return SetSelectPulse(root, text(op, "key"), num(op)); };
    (*t)["select.tremor"] = [text, num](Scene&, Value& root, const Value& op, auto&) { return SetSelectTremor(root, text(op, "key"), num(op)); };
    (*t)["pour.number"] = [text, num](Scene&, Value& root, const Value& op, auto&) { return SetPourNumber(root, text(op, "key"), num(op)); };
    // 不给颜色时去掉，跟随用户的配色
    (*t)["text_color"] = [text](Scene&, Value& root, const Value& op, auto&) {
      const std::string key = text(op, "key"), hex = Opaque(text(op, "color"));
      if (key.empty()) return false;
      Value* o = FindObject(root, "text");
      if (o == nullptr) {
        if (hex.empty()) return true;
        o = &Set(root, "text", Object());
      }
      if (hex.empty()) Remove(*o, key);
      else Set(*o, key, String(hex));
      if (o->object.empty()) Remove(root, "text");
      return true;
    };
    return t;
  }();
  return *table;
}

bool ReadScene(const Value& args, Value& root) {
  std::string error;
  return render::json::Parse(StringOf(&args, "scene"), root, error) && Scene::Valid(root);
}

Value Result(Value& root) { return Object({{"scene", String(Write(root, true))}, {"view", Scene(root).View()}}); }

}  // namespace

Value SceneView(const Value& args) {
  Value root;
  if (!ReadScene(args, root)) return Error("not a scene");
  return Object({{"view", Scene(root).View()}});
}

Value SceneEdit(const Value& args) {
  Value root;
  if (!ReadScene(args, root)) return Error("not a scene");
  Scene scene(root);
  std::pair<int, int> added{0, -1};
  if (const Value* ops = args.Find("ops")) {
    for (const Value& op : ops->array) {
      const std::string name = StringOf(&op, "op");
      const auto edit = Edits().find(name);
      if (edit == Edits().end()) return Error("unknown op '" + name + "'");
      if (!edit->second(scene, root, op, added)) return Error("cannot apply '" + name + "'");
    }
  }
  Value out = Result(root);
  if (added.second >= 0) Set(out, "added", Numbers({static_cast<double>(added.first), static_cast<double>(added.second)}));
  return out;
}

// 一份看上去和普通样式一样的场景：颜色跟随用户的配色和深浅色，没有灯光，没有装饰。style 是外观文件里的键
Value SceneBlank(const Value& args) {
  Value root = Object({
      {"version", Number(1)},
      {"name", String(StringOf(&args, "name"))},
      {"colors", String("user")},
      {"materials", Object({{"panel", Object({{"base", String("#FCFCFD")}, {"roughness", Number(1)}})},
                            {"selected", Object({{"base", String("#E0EEFF")}, {"roughness", Number(1)}})}})},
      {"slots", Object({{"panel", Object({{"material", String("panel")}})}, {"selected", Object({{"material", String("selected")}})}})},
      {"ambient", Object({{"color", String("#FFFFFF")}, {"intensity", Number(1)}})},
  });
  Scene scene(root);
  const Value* style = FindObject(&args, "style");
  const bool shadow = StringOf(style, "shadow_mode", "system") != "none";
  if (shadow) Set(*scene.Slot("panel"), "elevation", Number(5));
  if (FlagOf(style, "highlight_shadow")) Set(*scene.Slot("selected"), "elevation", Number(2));

  auto outline = [&](const char* slot, const std::string& prefix) {
    static constexpr std::array<const char*, 4> sides{"top", "right", "bottom", "left"};
    static constexpr std::array<const char*, 4> corners{"top_left", "top_right", "bottom_right", "bottom_left"};
    auto n = [&](const std::string& key, double fallback) { return NumberOf(style, prefix + key, fallback); };
    const bool segmented = FlagOf(style, prefix + "segmented"), per_side = segmented || FlagOf(style, prefix + "per_side");
    std::string color = Opaque(StringOf(style, prefix + "color"));
    if (color.empty()) color = "#808894";
    const double width = n("width", 0);
    if (!per_side) {
      if (width > 0) scene.SetOutline(slot, width, color, 1);
      return width > 0;
    }
    std::array<double, 4> s{}, c{}, span{};
    for (size_t i = 0; i < 4; ++i) s[i] = n(sides[i], 0);
    for (size_t i = 0; i < 4; ++i) {
      // 只分了四边的旧样式：角跟着相邻两条边里细的那条，边画到角的正中
      c[i] = segmented ? n(std::string("corner_") + corners[i], 0) : std::min(s[i], s[(i + 3) % 4]);
      span[i] = segmented ? n(std::string("span_") + sides[i], 0.8) : 1;
    }
    const double widest = std::max(*std::max_element(s.begin(), s.end()), *std::max_element(c.begin(), c.end()));
    if (widest <= 0) return false;
    scene.SetOutline(slot, widest, color, 1);
    if (std::all_of(s.begin(), s.end(), [&](double w) { return w == s[0]; }) && std::all_of(c.begin(), c.end(), [&](double w) { return w == s[0]; })) return true;
    Value part = Object({{"sides", Numbers({s[0], s[1], s[2], s[3]})}, {"corners", Numbers({c[0], c[1], c[2], c[3]})}, {"spans", Numbers({span[0], span[1], span[2], span[3]})}});
    if (segmented && FlagOf(style, prefix + "round_caps")) Set(part, "caps", String("round"));
    Set(*scene.Line(slot), "segments", std::move(part));
    return true;
  };
  // 没有描边时，普通样式边上有一条细线
  if (!outline("panel", "border_") && shadow) scene.SetOutline("panel", 1, "#808894", 0.33);
  outline("selected", "highlight_border_");
  if (!FlagOf(style, "show_highlight", true)) scene.SetSlot("selected", false);
  return Result(root);
}

// 自己保存的场景叫 my-<来自哪个场景>-<六位十六进制>，草稿叫 draft-<来自哪个场景>；“无”的草稿来自 blank
Value SceneIdentity(const Value& args) {
  const std::string id = StringOf(&args, "id");
  const size_t n = id.size();
  std::string kind = "original", base = id;
  if (n > 10 && id.compare(0, 3, "my-") == 0 && id[n - 7] == '-' && id.find_first_not_of("0123456789abcdef", n - 6) == std::string::npos) {
    kind = "own", base = id.substr(3, n - 10);
  } else if (n > 6 && id.compare(0, 6, "draft-") == 0) {
    kind = "draft", base = id.substr(6);
  }
  // 自己保存的直接改，不另起草稿；太长的截短，文件名不超过上限
  const std::string cut = base.substr(0, 160);
  return Object({{"kind", String(kind)}, {"base", String(base)}, {"draft", String(kind == "original" ? "draft-" + id.substr(0, 160) : id)}, {"own_prefix", String("my-" + cut + "-")}});
}

}  // namespace suzu::appearance
