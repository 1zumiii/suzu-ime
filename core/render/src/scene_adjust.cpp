// 用户在主题之上的调整
#include <algorithm>
#include <cmath>
#include <memory>

#include "scene_anchor.h"
#include "scene_glow.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {
namespace {

bool SameColor(const Rgba& a, const Rgba& b) noexcept {
  return a.r == b.r && a.g == b.g && a.b == b.b && std::abs(a.a - b.a) <= 1;
}

// 换成 to，明暗关系照旧：底色与发光各自相对主色的亮度不变。opacity 是颜色之外另有的不透明度
// keep_gradient：渐变的另一端是用户自己挑的颜色，照写的留着
void Recolor(SurfaceMaterial& m, const Rgba& from, const Rgba& to, float opacity, bool keep_gradient) noexcept {
  const LinearColor a = ToLinear(from), b = ToLinear(to);
  auto peak = [](const LinearColor& c) { return std::max({c.r, c.g, c.b}); };
  auto scaled = [&](const LinearColor& old, float limit) {
    const float k = std::min(limit, peak(old) / std::max(1e-3f, peak(a)));
    return LinearColor{b.r * k, b.g * k, b.b * k};
  };
  // 主色是黑的就没有比例可言，直接换成新颜色
  m.base = peak(a) > 1e-3f ? scaled(m.base, 1.0f) : b;
  const LinearColor glow = m.emission;
  m.emission = scaled(m.emission, 8.0f);
  m.opacity = opacity * to.a / 255.0f;
  m.gradient = m.gradient && keep_gradient;
  // 另一端没有单独写发光时，跟着这一端
  if (m.emission_end.r == glow.r && m.emission_end.g == glow.g && m.emission_end.b == glow.b) m.emission_end = m.emission;
  if (!m.gradient) m.stops = 0;
  m.stop_base[0] = m.base, m.stop_glow[0] = m.emission;
}

}  // namespace

void ShowBackdrop(const SceneTheme& theme, SceneFrame& frame) noexcept {
  if (!(theme.frost > 0.0f) || frame.panel < 0 || static_cast<size_t>(frame.panel) >= frame.scene.elements.size()) return;
  SurfaceMaterial& m = frame.scene.elements[static_cast<size_t>(frame.panel)].material;
  m.opacity *= 1.0f - theme.frost;
  m.grain *= 2.5f;  // 变透之后颗粒跟着变淡，补回来
  frame.scene.see_through = 1.0f - m.opacity;
}

bool SceneAdjust::operator==(const SceneAdjust& o) const noexcept {
  return light == o.light && shadow == o.shadow && speed == o.speed && recolor == o.recolor &&
         (!recolor || (SameColor(panel, o.panel) && panel.a == o.panel.a && SameColor(selected, o.selected) &&
                       selected.a == o.selected.a));
}

void SceneTheme::Adjust(const SceneAdjust& a) {
  for (SceneThemeLight& l : lights) {
    const auto dim = [&](LinearColor& c) { c = LinearColor{c.r * a.light, c.g * a.light, c.b * a.light}; };
    dim(l.color), l.shadow = std::min(1.0f, l.shadow * a.shadow);
    for (SceneAction& x : l.props.actions) dim(x.pose.glow);
    for (ScenePartState& x : l.props.states) dim(x.pose.glow);
  }
  for (SceneSlot* s : {&panel, &header, &item, &selected, &base, &pager}) {
    s->elevation *= a.shadow;
    s->shadow.opacity = std::min(1.0f, s->shadow.opacity * a.shadow);
    s->outline_speed *= a.speed;
  }
  contact = std::min(1.0f, contact * a.shadow);
  if (pixel != nullptr) {
    auto own = std::make_shared<PixelTheme>(*pixel);
    own->light *= a.light, own->speed *= a.speed;
    pixel = std::move(own);
  }
  transitions.speed *= a.speed;
  auto pace = [&](float& period) { period = a.speed > 0.0f ? period / a.speed : 0.0f; };
  for (SceneThemeLight& l : lights) pace(l.motion.period_s), pace(l.pulse.period_s);
  for (SceneThemeModel& m : models) {
    m.spin = Vec3{m.spin.x * a.speed, m.spin.y * a.speed, m.spin.z * a.speed};
    pace(m.motion.period_s);
    AdjustGlow(m.light, m.shadow, a);
    pace(m.props.route.period_s);
  }
  for (SceneThemeRing& r : rings) r.speed *= a.speed, AdjustGlow(r.light, r.shadow, a);
  for (SceneThemeHalo& h : halos) pace(h.motion.period_s), pace(h.pulse.period_s);
  for (SceneThemeSprite& m : sprites) for (ScenePartState& s : m.props.states) s.fps *= a.speed;
  for (SceneThemeParticles& m : particles) m.pace *= a.speed;
  for (SceneThemeSprite& m : sprites) m.fps *= a.speed, pace(m.motion.period_s), pace(m.props.route.period_s);
  for (SceneSlot* slot : {&panel, &header, &item, &selected, &base, &pager}) slot->fx.line_speed *= a.speed, slot->fx.noise_rate *= a.speed, pace(slot->fx.sweep_period);
  if (!a.recolor) return;
  auto recolor = [this](SceneSlot& slot, const Rgba& from, const Rgba& to) {
    Recolor(slot.material, from, to, user_colors ? slot.material.opacity : 1.0f, user_colors);
  };
  if (!SameColor(a.panel, panel_color)) {
    if (panel.enabled) {
      recolor(panel, panel_color, a.panel);
    } else {
      recolor(item, panel_color, a.panel);
      // 跟随用户配色的场景里，输入码底板与卡片颜色不同就是单独挑的，照写的留着
      if (!user_colors || SameColor(header_color, panel_color)) recolor(header, panel_color, a.panel);
    }
  }
  if (!SameColor(a.selected, selected_color)) recolor(selected, selected_color, a.selected);
}

bool SceneConsumes(const DrawCommand& cmd) noexcept {
  return cmd.kind == DrawOpKind::kDrawShadow ||
         ((cmd.kind == DrawOpKind::kFillRoundedRect || cmd.kind == DrawOpKind::kStrokeRoundedRect) &&
          cmd.layer != RenderLayer::kBackgroundArt);
}

float SceneTextLift(const SceneTheme& theme, const DrawCommand& cmd, float s) noexcept {
  return cmd.selected && theme.selected.enabled ? std::round(theme.selected.lift * s) : 0.0f;
}

void SceneTheme::ApplyLayout(Appearance& ap) const noexcept {
  const bool row = ap.orientation == LayoutOrientation::kHorizontal;
  auto least = [](float& to, float v) { to = std::max(to, v); };
  least(ap.item_gap, layout.item_gap);
  least(ap.item_height, layout.item_height);
  least(ap.item_padding_x, layout.item_padding * 2.0f);
  if (ap.item_padding_left >= 0.0f) least(ap.item_padding_left, layout.item_padding);
  if (ap.item_padding_right >= 0.0f) least(ap.item_padding_right, layout.item_padding);
  least(ap.row_gap, row ? layout.row_gap : layout.column_gap);
  if (ap.line_gap >= 0.0f) least(ap.line_gap, layout.column_gap);
  else if (layout.column_gap > 0.0f) ap.line_gap = layout.column_gap;
  if (row) ap.pager_offset_x += layout.pager_shift;
  least(ap.card_compact, layout.compact);
}

bool SceneTheme::Animated() const noexcept {
  return (pixel != nullptr && pixel->speed > 0.0f) ||
         std::any_of(particles.begin(), particles.end(), [](const SceneThemeParticles& m) { return m.rate > 0.0f && m.pace > 0.0f; }) ||
         (pixel == nullptr && transitions.select.tremor.Active() && transitions.speed > 0.0f) ||
         std::any_of(lights.begin(), lights.end(), [](const SceneThemeLight& l) { return Moving(l.motion) || Moving(l.pulse) || l.props.StatesMove(1, 0.0f); }) ||
         std::any_of(models.begin(), models.end(), [](const SceneThemeModel& m) {
           return m.spin.x != 0.0f || m.spin.y != 0.0f || m.spin.z != 0.0f || Moving(m.motion) || Moving(m.light.pulse) || m.props.route.Moves() || m.props.StatesMove(1, 0.0f);
         }) ||
         std::any_of(rings.begin(), rings.end(), [](const SceneThemeRing& r) { return r.speed != 0.0f || Moving(r.light.pulse) || r.props.StatesMove(1, 0.0f); }) ||
         std::any_of(halos.begin(), halos.end(), [](const SceneThemeHalo& h) { return Moving(h.motion) || Moving(h.pulse) || h.props.StatesMove(1, 0.0f); }) ||
         std::any_of(sprites.begin(), sprites.end(), [](const SceneThemeSprite& m) { return (m.props.states.empty() ? m.fps > 0.0f && m.art->frames.size() > 1 : m.props.StatesMove(static_cast<int>(m.art->frames.size()), m.fps)) || Moving(m.motion) || m.props.route.Moves(); }) ||
         (panel.enabled && panel.fx.Moves()) || (header.enabled && header.fx.Moves()) || (item.enabled && item.fx.Moves()) || (selected.enabled && selected.fx.Moves()) || (base.enabled && base.fx.Moves()) || (pager.enabled && pager.fx.Moves()) ||
         panel.outline_speed != 0.0f || header.outline_speed != 0.0f || item.outline_speed != 0.0f ||
         selected.outline_speed != 0.0f || base.outline_speed != 0.0f || (pager.enabled && pager.outline_speed != 0.0f);
}

bool SceneTheme::HasStates() const noexcept {
  const auto any = [](const auto& list) { return std::any_of(list.begin(), list.end(), [](const auto& m) { return !m.props.states.empty(); }); };
  return any(models) || any(sprites) || any(halos) || any(rings) || any(lights);
}

void SceneTheme::NumberStates() noexcept {
  int next = 0;
  const auto add = [&](auto& list) { for (auto& m : list) m.props.machine = m.props.states.empty() ? -1 : next++; };
  add(models), add(sprites), add(halos), add(rings), add(lights);
}

float SceneTheme::ReactTail() const noexcept {
  float most = 0.0f;
  const auto add = [&](const auto& list) {
    for (const auto& m : list) most = std::max(most, m.props.Reacts() ? std::max(0.01f, m.props.Tail()) : 0.0f);
  };
  add(models), add(sprites), add(halos), add(rings), add(lights);
  return most;
}

}  // namespace suzu::render
