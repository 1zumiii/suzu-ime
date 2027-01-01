#include "scene_editor.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <string_view>

namespace suzu::appearance {
namespace {

constexpr int kPartModel = 2, kPartRing = 3;

struct LayoutSpec {
  const char* key;
  double hi;
};

constexpr std::array<LayoutSpec, 7> kLayoutSpecs{{
    {"item_gap", 40},
    {"item_height", 80},
    {"item_padding", 40},
    {"row_gap", 60},
    {"column_gap", 60},
    {"pager_shift", 40},
    {"compact", 1},
}};

double RoundHundredths(double v) { return std::round(v * 100.0) / 100.0; }

bool SupportsPartLight(int kind) { return kind == kPartModel || kind == kPartRing; }

std::string OpaqueHex(std::string_view s) {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return {};
  for (size_t i = 1; i < s.size(); ++i) {
    if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return {};
  }
  std::string out(s.substr(0, 7));
  for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

bool AnyPartHas(const Value& root, const char* list_key, std::initializer_list<const char*> keys) {
  const Value* list = root.Find(list_key);
  if (list == nullptr || !list->Is(Value::Kind::kArray)) return false;
  for (const Value& p : list->array) {
    if (!p.Is(Value::Kind::kObject)) continue;
    for (const char* k : keys) {
      if (p.Find(k) != nullptr) return true;
    }
  }
  return false;
}

}  // namespace

Value LayoutView(const Value& root) {
  const Value* l = FindObject(&root, "layout");
  Value out = Object();
  for (const LayoutSpec& s : kLayoutSpecs) Set(out, s.key, Number(NumberOf(l, s.key, 0)));
  return out;
}

bool SetLayoutNumber(Value& root, std::string_view key, double value) {
  const auto it = std::find_if(kLayoutSpecs.begin(), kLayoutSpecs.end(), [&](const LayoutSpec& s) { return key == s.key; });
  if (it == kLayoutSpecs.end() || !std::isfinite(value)) return false;
  const double v = RoundHundredths(std::clamp(value, 0.0, it->hi));
  Value* l = FindObject(root, "layout");
  if (v <= 0.0) {
    if (l == nullptr) return true;
    Remove(*l, it->key);
    if (l->object.empty()) Remove(root, "layout");
    return true;
  }
  if (l == nullptr) l = &Set(root, "layout", Object());
  Set(*l, it->key, Number(v));
  return true;
}

void UpgradeSlots(Value& root) {
  Value* slots = FindObject(root, "slots");
  if (slots == nullptr) return;
  bool held = false;
  if (Value* base = FindObject(*slots, "base")) {
    const double h = NumberOf(base, "height", 6);
    const bool caps = FlagOf(base, "caps");
    if (base->Find("sides") == nullptr) Set(*base, "sides", Numbers({h, caps ? h : 0, h, caps ? h : 0}));
    if (caps && base->Find("pager") == nullptr) Set(*base, "pager", Bool(true));
    Remove(*base, "height");
    Remove(*base, "caps");
    held = FlagOf(base, "pager");
  }
  if (Value* item = FindObject(*slots, "item"); item != nullptr && item->Find("pager") != nullptr) {
    const bool card = FlagOf(item, "pager");
    Remove(*item, "pager");
    if (card && !held && slots->Find("pager") == nullptr) {
      const Value same = *item;
      Set(*slots, "pager", same);
    }
  }
}

bool NeedsRecentScene(const Value& root) {
  if (root.Find("frost") != nullptr || root.Find("layout") != nullptr || root.Find("pixel") != nullptr ||
      root.Find("transitions") != nullptr) return true;
  if (const Value* materials = FindObject(&root, "materials")) {
    for (const auto& [_, m] : materials->object) {
      if (m.Is(Value::Kind::kObject) && (m.Find("reflect") != nullptr || m.Find("lit") != nullptr || !StringOf(FindObject(&m, "dots"), "shape").empty() || !StringOf(FindObject(&m, "dots"), "color").empty())) return true;
    }
  }
  if (const Value* slots = FindObject(&root, "slots")) {
    if (slots->Find("base") != nullptr || slots->Find("pager") != nullptr || FlagOf(FindObject(slots, "item"), "pager")) return true;
    for (const auto& [_, s] : slots->object) {
      if (const Value* line = FindObject(&s, "outline"); line != nullptr && (line->Find("bloom") != nullptr || line->Find("align") != nullptr)) return true;
    }
  }
  return AnyPartHas(root, "models", {"light", "shadow", "gem", "bloom", "lit"}) ||
         AnyPartHas(root, "rings", {"light", "shadow", "bloom", "depth"});
}

bool NeedsSurroundings(const Value& root) {
  if (root.Find("environment") != nullptr || root.Find("contact") != nullptr || AnyPartHas(root, "models", {"react"})) return true;
  if (const Value* materials = FindObject(&root, "materials"); materials != nullptr && std::any_of(materials->object.begin(), materials->object.end(), [](const auto& m) {
        const Value* g = FindObject(&m.second, "gradient");
        return g != nullptr && g->Find("colors") != nullptr;
      })) return true;
  const Value* slots = FindObject(&root, "slots");
  return slots != nullptr && std::any_of(slots->object.begin(), slots->object.end(), [](const auto& s) {
    const Value* line = FindObject(&s.second, "outline");
    return FindObject(&s.second, "glass") != nullptr || FindObject(&s.second, "shadow") != nullptr || (line != nullptr && line->Find("stops") != nullptr);
  });
}

namespace {

// 与引擎读主题时相同：只取色相，最亮的一项提到顶。gain 为再乘上的亮度
std::string HueOf(const std::string& hex, double gain) {
  const std::string c = OpaqueHex(hex);
  double v[3] = {1, 1, 1};
  if (!c.empty()) {
    for (size_t i = 0; i < 3; ++i) {
      const double x = std::stoi(c.substr(1 + i * 2, 2), nullptr, 16) / 255.0;
      v[i] = x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    }
  }
  const double most = std::max({v[0], v[1], v[2]});
  std::string out = "#";
  for (const double x : v) {
    const double y = (most > 1e-3 ? x / most : 1.0) * gain;
    const int n = static_cast<int>(std::lround((y <= 0.0031308 ? y * 12.92 : 1.055 * std::pow(y, 1 / 2.4) - 0.055) * 255));
    out += "0123456789ABCDEF"[n / 16];
    out += "0123456789ABCDEF"[n % 16];
  }
  return out;
}

struct NumberSpec { const char* key; double lo, hi, fallback; };
constexpr NumberSpec kEnvironment[] = {{"turn", -360, 360, 0}, {"size", 0.2, 3, 1}, {"soft", 0, 1, 0}};
constexpr NumberSpec kGlass[] = {{"thickness", 1, 40, 6}, {"bend", 0, 1, 1}, {"dispersion", 0, 1, 0}, {"shine", 0, 4, 1}, {"soft", 0, 1, 0.07}, {"tint", 0, 1, 0}};

template <size_t N>
const NumberSpec* FindSpec(const NumberSpec (&all)[N], std::string_view key) {
  for (const NumberSpec& s : all) if (key == s.key) return &s;
  return nullptr;
}

}  // namespace

// 没写的颜色留空：引擎从主题自己的光里取，取到的写在 auto 里供界面显示
Value EnvironmentView(const Value& root) {
  const Value* e = FindObject(&root, "environment");
  Value out = Object({{"intensity", Number(e != nullptr ? NumberOf(e, "intensity", 1) : 0)}});
  for (const NumberSpec& s : kEnvironment) Set(out, s.key, Number(NumberOf(e, s.key, s.fallback)));
  for (const char* key : {"sky", "ground", "window"}) Set(out, key, String(StringOf(e, key)));
  const std::string ambient = StringOf(FindObject(&root, "ambient"), "color");
  std::string lamp = ambient;
  if (const Value* lights = root.Find("lights"); lights != nullptr && lights->Is(Value::Kind::kArray)) {
    const auto shown = std::find_if(lights->array.begin(), lights->array.end(), [](const Value& l) { return !FlagOf(&l, "hidden"); });
    if (shown != lights->array.end()) lamp = StringOf(&*shown, "color");
  }
  Set(out, "auto", Object({{"sky", String(HueOf(ambient, 1))}, {"ground", String(HueOf(ambient, 0.22))}, {"window", String(HueOf(lamp, 1))}}));
  return out;
}

Value GlassView(const Value* slot) {
  const Value* g = FindObject(slot, "glass");
  if (g == nullptr) return Value{};
  const std::string color = OpaqueHex(StringOf(g, "color"));
  Value out = Object({{"color", String(color.empty() ? "#FFFFFF" : color)}});
  for (const NumberSpec& s : kGlass) Set(out, s.key, Number(NumberOf(g, s.key, s.fallback)));
  return out;
}

bool SetGlassNumber(Value& slot, std::string_view key, double value) {
  Value* g = FindObject(slot, "glass");
  const NumberSpec* s = FindSpec(kGlass, key);
  if (g == nullptr || s == nullptr || !std::isfinite(value)) return false;
  const double v = RoundHundredths(std::clamp(value, s->lo, s->hi));
  if (key == "dispersion" && v <= 0.0) Remove(*g, key);  // 没有色散时，旧版也能打开
  else Set(*g, key, Number(v));
  return true;
}

bool SetGlassColor(Value& slot, std::string_view hex) {
  Value* g = FindObject(slot, "glass");
  const std::string color = OpaqueHex(hex);
  if (g == nullptr || color.empty()) return false;
  Set(*g, "color", String(color));
  return true;
}

bool SetEnvironmentNumber(Value& root, std::string_view key, double value) {
  const NumberSpec* s = FindSpec(kEnvironment, key);
  if ((s == nullptr && key != "intensity") || !std::isfinite(value)) return false;
  const double v = RoundHundredths(s != nullptr ? std::clamp(value, s->lo, s->hi) : std::clamp(value, 0.0, 2.0));
  if (s == nullptr && v <= 0.0) {
    Remove(root, "environment");
    return true;
  }
  Value* e = FindObject(root, "environment");
  if (e == nullptr) e = &Set(root, "environment", Object());
  Set(*e, key, Number(v));
  return true;
}

bool SetEnvironmentColor(Value& root, std::string_view key, std::string_view hex) {
  Value* e = FindObject(root, "environment");
  if (e == nullptr || (key != "sky" && key != "ground" && key != "window")) return false;
  const std::string color = OpaqueHex(std::string(hex));
  if (color.empty()) Remove(*e, key);
  else Set(*e, key, String(color));
  return true;
}

bool HasPartLight(const Value& root) {
  for (const char* list_key : {"models", "rings"}) {
    const Value* list = root.Find(list_key);
    if (list == nullptr || !list->Is(Value::Kind::kArray)) continue;
    for (const Value& p : list->array) {
      if (!p.Is(Value::Kind::kObject)) continue;
      const Value* l = FindObject(&p, "light");
      if (l != nullptr && NumberOf(l, "intensity", 1) > 0 && OpaqueHex(StringOf(l, "color", "#FFFFFF")) != "#000000") {
        return true;
      }
    }
  }
  return false;
}

bool SetPartLight(int kind, Value& part, bool on) {
  if (!SupportsPartLight(kind)) return false;
  if (!on) {
    Remove(part, "light");
    return true;
  }
  if (FindObject(part, "light") != nullptr) return true;
  std::string color = kind == kPartRing ? OpaqueHex(StringOf(&part, "color")) : std::string{};
  if (color.empty()) color = "#FFFFFF";
  Set(part, "light", Object({{"color", String(color)}, {"intensity", Number(1)}}));
  return true;
}

bool SetPartLightColor(int kind, Value& part, std::string_view hex) {
  if (!SupportsPartLight(kind)) return false;
  Value* l = FindObject(part, "light");
  const std::string c = OpaqueHex(hex);
  if (l == nullptr || c.empty()) return false;
  Set(*l, "color", String(c));
  return true;
}

bool SetPartLightNumber(int kind, Value& part, std::string_view key, double value) {
  if (!SupportsPartLight(kind) || !std::isfinite(value)) return false;
  Value* l = FindObject(part, "light");
  if (l == nullptr) return false;
  if (key == "intensity") {
    Set(*l, "intensity", Number(RoundHundredths(std::clamp(value, 0.0, 20.0))));
    return true;
  }
  if (key == "height") {
    Set(*l, "height", Number(RoundHundredths(std::clamp(value, 1.0, 200.0))));
    return true;
  }
  return false;
}

bool SetPartLightPulse(int kind, Value& part, bool on) {
  if (!SupportsPartLight(kind)) return false;
  Value* l = FindObject(part, "light");
  if (l == nullptr) return false;
  if (!on) {
    Remove(*l, "pulse");
    return true;
  }
  if (FindObject(*l, "pulse") == nullptr) Set(*l, "pulse", Object({{"amount", Number(0.35)}, {"period", Number(3)}}));
  return true;
}

bool SetPartLightPulseNumber(int kind, Value& part, std::string_view key, double value) {
  if (!SupportsPartLight(kind) || !std::isfinite(value)) return false;
  if (key != "amount" && key != "period" && key != "phase") return false;
  Value* l = FindObject(part, "light");
  if (l == nullptr) return false;
  Value* p = FindObject(*l, "pulse");
  if (p == nullptr) p = &Set(*l, "pulse", Object({{"amount", Number(0.35)}, {"period", Number(3)}}));
  const double v = key == "amount" ? std::clamp(value, 0.0, 1.0)
                   : key == "period" ? std::clamp(value, 0.5, 600.0)
                                     : value;
  Set(*p, key, Number(RoundHundredths(v)));
  return true;
}

namespace {

double RoundThousandths(double v) { return std::round(v * 1000.0) / 1000.0; }

Value& EnsureSelect(Value& root) {
  Value* tr = FindObject(root, "transitions");
  if (tr == nullptr) tr = &Set(root, "transitions", Object());
  Value* sel = FindObject(*tr, "select");
  if (sel == nullptr) sel = &Set(*tr, "select", Object());
  return *sel;
}

void CleanupSelect(Value& root) {
  Value* tr = FindObject(root, "transitions");
  if (tr == nullptr) return;
  if (Value* sel = FindObject(*tr, "select")) {
    if (Value* p = FindObject(*sel, "pulse")) {
      if (NumberOf(p, "outline_bloom", 0) <= 0 && NumberOf(p, "glow", 0) <= 0 && NumberOf(p, "scale", 0) <= 0) {
        Remove(*sel, "pulse");
      }
    }
    if (Value* q = FindObject(*sel, "tremor")) {
      if (NumberOf(q, "amount", 0) <= 0 && NumberOf(q, "flicker", 0) <= 0) Remove(*sel, "tremor");
    }
    const std::string style = StringOf(sel, "style", "jump");
    if (style == "jump" && FindObject(*sel, "pulse") == nullptr && FindObject(*sel, "tremor") == nullptr) {
      Remove(*tr, "select");
    }
  }
  if (tr->object.empty()) Remove(root, "transitions");
}

}  // namespace

Value TransitionsView(const Value& root) {
  const Value* tr = FindObject(&root, "transitions");
  const Value* sel = FindObject(tr, "select");
  const Value* p = FindObject(sel, "pulse");
  std::string style = StringOf(sel, "style", "jump");
  if (style != "slide" && style != "glow") style = "jump";
  std::string feel = StringOf(sel, "feel", "smooth");
  if (feel != "bounce" && feel != "snappy") feel = "smooth";
  Value pulse = Object({
      {"duration", Number(NumberOf(p, "duration", 0.25))},
      {"outline_bloom", Number(NumberOf(p, "outline_bloom", 0))},
      {"glow", Number(NumberOf(p, "glow", 0))},
      {"scale", Number(NumberOf(p, "scale", 0))},
  });
  Value select = Object({
      {"style", String(style)},
      {"duration", Number(NumberOf(sel, "duration", 0.18))},
      {"feel", String(feel)},
      {"rise", Number(NumberOf(sel, "rise", 0.05))},
      {"fade", Number(NumberOf(sel, "fade", 0.35))},
      {"pulse", std::move(pulse)},
      {"tremor", Object({{"amount", Number(NumberOf(FindObject(sel, "tremor"), "amount", 0))},
                         {"flicker", Number(NumberOf(FindObject(sel, "tremor"), "flicker", 0))},
                         {"rate", Number(NumberOf(FindObject(sel, "tremor"), "rate", 8))}})},
  });
  return Object({{"select", std::move(select)}});
}

bool SetSelectStyle(Value& root, std::string_view style) {
  if (style != "jump" && style != "slide" && style != "glow") return false;
  if (style == "jump") {
    if (Value* tr = FindObject(root, "transitions")) {
      if (Value* sel = FindObject(*tr, "select")) Remove(*sel, "style");
    }
    CleanupSelect(root);
    return true;
  }
  Set(EnsureSelect(root), "style", String(style));
  return true;
}

bool SetSelectFeel(Value& root, std::string_view feel) {
  if (feel != "smooth" && feel != "bounce" && feel != "snappy") return false;
  Value& sel = EnsureSelect(root);
  if (feel == "smooth") Remove(sel, "feel");
  else Set(sel, "feel", String(feel));
  CleanupSelect(root);
  return true;
}

bool SetSelectNumber(Value& root, std::string_view key, double value) {
  if (!std::isfinite(value)) return false;
  double lo = 0.01, hi = 2.0;
  if (key == "snap_after") {
    lo = 0.0;
    hi = 5.0;
  } else if (key != "duration" && key != "rise" && key != "fade") {
    return false;
  }
  Set(EnsureSelect(root), key, Number(RoundHundredths(std::clamp(value, lo, hi))));
  return true;
}

bool SetSelectTremor(Value& root, std::string_view key, double value) {
  if (!std::isfinite(value)) return false;
  double lo = 0.0, hi = 1.0;
  if (key == "amount") hi = 4.0;
  else if (key == "rate") lo = 0.5, hi = 20.0;
  else if (key != "flicker") return false;
  Value& sel = EnsureSelect(root);
  Value* q = FindObject(sel, "tremor");
  if (q == nullptr) q = &Set(sel, "tremor", Object());
  Set(*q, key, Number(RoundHundredths(std::clamp(value, lo, hi))));
  CleanupSelect(root);
  return true;
}

// 默认受光，只在关掉时写出来
bool SetLit(Value& target, bool on) {
  if (on) Remove(target, "lit");
  else Set(target, "lit", Bool(false));
  return true;
}

// 纹理：none、dot、square、hex。圆点和网线换来换去时，粗细和间距各用各的默认值
bool SetTexture(Value& material, std::string_view shape) {
  if (shape == "none") {
    Remove(material, "dots");
    return true;
  }
  if (shape != "dot" && shape != "square" && shape != "hex") return false;
  const Value* old = FindObject(material, "dots");
  const std::string was = old == nullptr ? "none" : StringOf(old, "shape", "dot");
  if (was == shape) return true;
  if (shape == "dot") Set(material, "dots", Object({{"spacing", Number(12)}, {"radius", Number(1)}, {"strength", Number(0.15)}}));
  else if (was == "none" || was == "dot") Set(material, "dots", Object({{"shape", String(shape)}, {"layer", String("front")}, {"spacing", Number(5)}, {"radius", Number(0.25)}, {"strength", Number(0.5)}}));
  else Set(*FindObject(material, "dots"), "shape", String(shape));
  return true;
}

// 网画在文字后面（提亮）还是前面（遮光）。两种的强弱不是一回事，换的时候各用各的默认值
bool SetTextureLayer(Value& material, std::string_view layer) {
  Value* d = FindObject(material, "dots");
  if ((layer != "front" && layer != "back") || d == nullptr || StringOf(d, "shape", "dot") == "dot") return false;
  if (StringOf(d, "layer", "back") == layer) return true;
  if (layer == "front") Set(*d, "layer", String("front"));
  else Remove(*d, "layer");
  Set(*d, "strength", Number(layer == "front" ? 0.5 : 0.15));
  return true;
}

bool SetSelectPulse(Value& root, std::string_view key, double value) {
  if (!std::isfinite(value)) return false;
  double v = 0.0;
  if (key == "duration") v = RoundHundredths(std::clamp(value, 0.01, 2.0));
  else if (key == "outline_bloom" || key == "glow") v = RoundHundredths(std::clamp(value, 0.0, 8.0));
  else if (key == "scale") v = RoundThousandths(std::clamp(value, 0.0, 0.25));
  else return false;

  Value& sel = EnsureSelect(root);
  Value* p = FindObject(sel, "pulse");
  if (p == nullptr) {
    if (key != "duration" && v <= 0.0) {
      CleanupSelect(root);
      return true;
    }
    p = &Set(sel, "pulse", Object());
  }
  if (key != "duration" && v <= 0.0) Remove(*p, key);
  else Set(*p, key, Number(v));
  CleanupSelect(root);
  return true;
}

namespace {

struct PourField { const char* key; double lo, hi, fallback; };
constexpr PourField kPour[] = {{"rise", 0.05, 3, 0.3}, {"flow", 0.05, 3, 0.27}, {"drain", 0.05, 3, 0.3},
                               {"linger", 0.05, 5, 1.2}, {"stir", 0, 2, 1}, {"calm", 0.05, 5, 1.3}};

}  // namespace

// 没有像素装置时为 null，界面据此决定显示哪一组换选设置
Value PourView(const Value& root) {
  const Value* pixel = FindObject(&root, "pixel");
  if (pixel == nullptr) return Value{};
  const Value* pour = FindObject(pixel, "pour");
  Value v = Object();
  for (const PourField& f : kPour) Set(v, f.key, Number(NumberOf(pour, f.key, f.fallback)));
  return v;
}

bool SetPourNumber(Value& root, std::string_view key, double value) {
  Value* pixel = FindObject(root, "pixel");
  if (pixel == nullptr || !std::isfinite(value)) return false;
  for (const PourField& f : kPour) {
    if (key != f.key) continue;
    Value* pour = FindObject(*pixel, "pour");
    if (pour == nullptr) pour = &Set(*pixel, "pour", Object());
    const double v = RoundHundredths(std::clamp(value, f.lo, f.hi));
    if (v == f.fallback) Remove(*pour, key);
    else Set(*pour, key, Number(v));
    if (pour->object.empty()) Remove(*pixel, "pour");
    return true;
  }
  return false;
}

namespace {

// 效果的名字，存在底板（slot）还是材质里、哪个键，加上时的初值（0 的由别处写）
struct Effect { const char* name; bool slot; const char* key; double start; };
constexpr Effect kEffects[] = {{"glow", false, "emission", 0}, {"gradient", false, "gradient", 0}, {"texture", false, "dots", 0}, {"reflect", false, "reflect", 0.3},
                               {"outline", true, "outline", 0}, {"shadow", true, "elevation", 4}, {"lift", true, "lift", 2}, {"glass", true, "glass", 0}};

const Effect* FindEffect(std::string_view name) {
  for (const Effect& e : kEffects) if (name == e.name) return &e;
  return nullptr;
}

}  // namespace

bool HasEffect(const Value* slot, const Value* material, std::string_view name) {
  if (HasSurfaceFx(slot, name)) return true;
  const Effect* e = FindEffect(name);
  const Value* owner = e == nullptr ? nullptr : e->slot ? slot : material;
  return owner != nullptr && (owner->Find(e->key) != nullptr || (name == "shadow" && owner->Find("shadow") != nullptr));
}

Value EffectsOf(const Value* slot, const Value* material) {
  Value out = Array();
  for (const Effect& e : kEffects) if (HasEffect(slot, material, e.name)) out.array.push_back(String(e.name));
  ListSurfaceFx(slot, out);
  return out;
}

bool SetPlainEffect(Value& slot, Value& material, std::string_view name, bool on) {
  if (SetSurfaceFx(slot, name, on)) return true;
  const Effect* e = FindEffect(name);
  if (e == nullptr) return false;
  if (!on) {
    Remove(e->slot ? slot : material, e->key);
    if (name == "shadow") Remove(slot, "shadow");
  }
  else if (name == "texture") return SetTexture(material, "dot");
  // 折弯先用一半，字还认得清
  else if (name == "glass") Set(slot, "glass", Object({{"thickness", Number(6)}, {"bend", Number(0.5)}}));
  else if (e->start > 0) Set(e->slot ? slot : material, e->key, Number(e->start));
  return true;
}

namespace {

struct ShadowField { const char* key; double lo, hi, fallback; };
constexpr ShadowField kShadow[] = {{"opacity", 0, 1, 0.35}, {"blur", 0, 40, 8}, {"spread", 0, 20, 0}, {"x", -40, 40, 0}, {"y", -40, 40, 3}};

}  // namespace

// 没有自己指定时为 null
Value ShadowView(const Value* slot) {
  const Value* w = FindObject(slot, "shadow");
  if (w == nullptr) return Value{};
  const std::string color = OpaqueHex(StringOf(w, "color"));
  Value out = Object({{"color", String(color.empty() ? "#000000" : color)}});
  for (const ShadowField& f : kShadow) Set(out, f.key, Number(NumberOf(w, f.key, f.fallback)));
  return out;
}

bool SetOwnShadow(Value& slot, bool on) {
  if (on == (FindObject(slot, "shadow") != nullptr)) return true;
  if (on) {
    Set(slot, "shadow", Object({{"color", String("#000000")}, {"opacity", Number(0.35)}, {"blur", Number(8)}, {"y", Number(3)}}));
    return true;
  }
  Remove(slot, "shadow");
  if (slot.Find("elevation") == nullptr) Set(slot, "elevation", Number(4));   // 投影还在，只是换成按高度算
  return true;
}

bool SetShadowNumber(Value& slot, std::string_view key, double value) {
  Value* w = FindObject(slot, "shadow");
  if (w == nullptr || !std::isfinite(value)) return false;
  for (const ShadowField& f : kShadow) {
    if (key == f.key) return Set(*w, f.key, Number(RoundHundredths(std::clamp(value, f.lo, f.hi)))), true;
  }
  return false;
}

bool SetShadowColor(Value& slot, std::string_view color) {
  Value* w = FindObject(slot, "shadow");
  const std::string hex = OpaqueHex(color);
  if (w == nullptr || hex.empty()) return false;
  Set(*w, "color", String(hex));
  return true;
}

bool Keeps(const Value& op, const Value& target, std::string_view key) { return FlagOf(&op, "keep") && target.Find(key) != nullptr; }

}  // namespace suzu::appearance
