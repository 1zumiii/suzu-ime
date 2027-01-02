// 粒子的几组现成参数。只是数据，套用之后每一项都能再改

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "scene_editor.h"

namespace suzu::appearance {
namespace {

constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kPresets{{
    {"sparks", R"({"anchor": "selected", "shape": "spark", "from": "edge", "outward": true, "direction": 0, "spread": 110,
      "burst": {"type": 16, "select": 14, "page": 28}, "life": [0.35, 0.85], "speed": [50, 190], "gravity": 200, "drag": 3.4,
      "size": [1.8, 3.2], "scale": [1, 0.5], "trail": 0.09, "colors": ["#FFEDB0", "#FFB836", "#FF6E1E", "#B23A12"], "fade": [0, 0.35], "bloom": 1.5})"},
    {"stardust", R"({"shape": "star", "from": "edge", "outward": true, "direction": 0, "spread": 70, "rate": 16, "burst": {"type": 6, "page": 14},
      "life": [1.2, 2.6], "speed": [4, 14], "size": [5, 13], "scale": [0.5, 1], "twinkle": 0.6, "vary": true,
      "colors": ["#FFC95C", "#86ABFF", "#CF9BFF"], "fade": [0.25, 0.5], "bloom": 0.8})"},
    {"bubbles", R"({"shape": "dot", "from": "edge", "side": "top", "direction": -90, "spread": 50, "rate": 6, "burst": {"type": 4, "page": 10, "over": 0.4},
      "life": [1.6, 3.2], "speed": [8, 24], "gravity": -8, "sway": {"amplitude": 5, "period": 1.8}, "size": [4, 12], "scale": [0.5, 1.15],
      "hollow": 0.85, "vary": true, "colors": ["#62B6F7", "#66D1C6", "#A29BF7"], "opacity": 0.85, "fade": [0.15, 0.15]})"},
    {"snow", R"({"shape": "dot", "from": "span", "position": [0.5, 0], "offset": [0, -30], "span": [1.1, 0], "rate": 16,
      "life": [2.6, 4.6], "speed": [14, 30], "direction": 90, "spread": 30, "sway": {"amplitude": 8, "period": 3},
      "size": [2.5, 6], "soft": 0.7, "vary": true, "colors": ["#FFFFFF", "#C3DAF5", "#9CBEE8"], "opacity": 0.95, "fade": [0.15, 0.3]})"},
    {"petals", R"({"shape": "petal", "from": "span", "position": [0.45, 0], "offset": [0, -28], "span": [1.1, 0], "rate": 5, "burst": {"page": 10, "over": 0.6},
      "life": [2.8, 4.6], "speed": [16, 32], "direction": 75, "spread": 40, "sway": {"amplitude": 12, "period": 3.2},
      "size": [7, 12], "spin": [-70, 70], "tumble": 0.3, "vary": true, "colors": ["#FFC4D6", "#F59BB8", "#FFDDE7"], "fade": [0.12, 0.3]})"},
}};

}  // namespace

bool UseParticlePreset(Value& part, std::string_view id) {
  const auto it = std::find_if(kPresets.begin(), kPresets.end(), [&](const auto& p) { return p.first == id; });
  Value next;
  std::string error;
  if (it == kPresets.end() || !render::json::Parse(it->second, next, error)) return false;
  for (const char* key : {"name", "hidden", "group", "when", "z", "seed"}) {
    if (const Value* v = part.Find(key)) Set(next, key, *v);
  }
  part = std::move(next);
  return true;
}

}  // namespace suzu::appearance
