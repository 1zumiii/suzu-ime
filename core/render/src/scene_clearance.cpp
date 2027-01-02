#include "suzu/render/scene_clearance.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {
namespace {

constexpr float kCell = 2.0f;          // 量到多细，dp
constexpr uint8_t kSolid = 128;        // 不透明度到一半才算挡得住字
constexpr int kThick = 3;              // 横竖都有这么多格才算，细线和尖角挡不住字

}  // namespace

void SceneClearance::Prepare(const SceneTheme& theme) {
  if (theme_ == theme.serial && theme_ != 0) return;
  theme_ = theme.serial, key_.clear();
  still_ = theme;
  still_.lights.clear(), still_.halos.clear(), still_.particles.clear();
  still_.glare = 0.0f, still_.contact = 0.0f, still_.environment = SceneEnvironment{};
  moves_ = {false, false};
  const auto settle = [&](auto& part) {
    if (part.anchor == SceneAnchor::kSelected) part.anchor = SceneAnchor::kItem;
    if (part.motion.x == 0.0f && part.motion.y == 0.0f && part.props.route.along == SceneRoute::Along::kNone) return;
    if (part.props.when != 2) moves_[0] = true;
    if (part.props.when != 1) moves_[1] = true;
  };
  for (SceneThemeModel& m : still_.models) settle(m), m.bloom = 0.0f, m.shadow = 0.0f, m.refract.on = false;
  for (SceneThemeLight& l : still_.lights) l.shadow = 0.0f;
  for (SceneThemeSprite& m : still_.sprites) settle(m), m.bloom = 0.0f;
}

void SceneClearance::Draw(const DisplayList& list, float s, double at) {
  if (!BuildScene(list, still_, s, at, frame_)) return;
  Scene& sc = frame_.scene;
  sc.glows.clear();
  for (SceneElement& e : sc.elements) e.shadow = SceneShadow{}, e.elevation = 0.0f;
  for (SceneRing& r : sc.rings) r.glow = 0.0f, r.shadow = 0.0f, r.bloom = 0.0f;
  int w = 0, h = 0;
  const int cell = std::max(1, static_cast<int>(std::lround(kCell * s)));
  if (!renderer_.RenderSmall(sc, cell, w, h, pixels_)) return;
  int x0 = w, y0 = h, x1 = 0, y1 = 0;
  square_.assign(static_cast<size_t>(w), 0);
  for (int y = 0; y < h; ++y) {
    const uint8_t* row = &pixels_[static_cast<size_t>(y) * static_cast<size_t>(w) * 4];
    // 以每一格为右下角的最大实心方块有多大
    int corner = 0, left = 0;
    for (int x = 0; x < w; ++x) {
      const int above = square_[static_cast<size_t>(x)];
      left = row[x * 4 + 3] >= kSolid ? std::min({corner, above, left}) + 1 : 0;
      corner = above, square_[static_cast<size_t>(x)] = left;
      if (left >= kThick) x0 = std::min(x0, x + 1 - kThick), x1 = std::max(x1, x + 1), y0 = std::min(y0, y + 1 - kThick), y1 = std::max(y1, y + 1);
    }
  }
  if (x1 <= x0) return;
  const float k = static_cast<float>(cell), ox = static_cast<float>(frame_.origin_x), oy = static_cast<float>(frame_.origin_y);
  solid_ = RectF{std::min(solid_.left, static_cast<float>(x0) * k - ox), std::min(solid_.top, static_cast<float>(y0) * k - oy),
                 std::max(solid_.right, static_cast<float>(x1) * k - ox), std::max(solid_.bottom, static_cast<float>(y1) * k - oy)};
}

const RectF& SceneClearance::Measure(const DisplayList& list, const SceneTheme& theme, float s) {
  Prepare(theme);
  std::vector<float> key{s, static_cast<float>(list.canvas_w), static_cast<float>(list.canvas_h), list.vertical ? 1.0f : 0.0f, list.header.top, list.header.bottom};
  for (const RectF& c : list.cells) key.insert(key.end(), {c.left, c.top, c.right, c.bottom});
  if (key == key_) return solid_;
  key_ = std::move(key);
  solid_ = RectF{0.0f, 0.0f, static_cast<float>(list.canvas_w), static_cast<float>(list.canvas_h)};
  Draw(list, s, 0.0);
  if (moves_[list.vertical ? 1 : 0]) {
    for (const double at : {1.3, 2.9, 4.7}) Draw(list, s, at);
  }
  return solid_;
}

}  // namespace suzu::render
