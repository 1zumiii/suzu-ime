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
  if (root.Find("frost") != nullptr || root.Find("layout") != nullptr || root.Find("pixel") != nullptr) return true;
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

}  // namespace suzu::appearance
