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

constexpr std::array<LayoutSpec, 6> kLayoutSpecs{{
    {"item_gap", 40},
    {"item_height", 80},
    {"item_padding", 40},
    {"row_gap", 60},
    {"column_gap", 60},
    {"pager_shift", 40},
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

bool NeedsRecentScene(const Value& root) {
  if (root.Find("frost") != nullptr || root.Find("layout") != nullptr || root.Find("pixel") != nullptr ||
      root.Find("transitions") != nullptr) return true;
  if (const Value* materials = FindObject(&root, "materials")) {
    for (const auto& [_, m] : materials->object) {
      if (m.Is(Value::Kind::kObject) && m.Find("reflect") != nullptr) return true;
    }
  }
  if (const Value* slots = FindObject(&root, "slots")) {
    for (const auto& [_, s] : slots->object) {
      if (const Value* line = FindObject(&s, "outline"); line != nullptr && line->Find("bloom") != nullptr) return true;
    }
  }
  return AnyPartHas(root, "models", {"light", "shadow", "gem", "bloom"}) ||
         AnyPartHas(root, "rings", {"light", "shadow", "bloom", "depth"});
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
    const std::string style = StringOf(sel, "style", "jump");
    if (style == "jump" && FindObject(*sel, "pulse") == nullptr) {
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

}  // namespace suzu::appearance
