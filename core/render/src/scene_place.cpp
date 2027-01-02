#include <algorithm>
#include <cmath>

#include "scene_anchor.h"
#include "scene_glow.h"
#include "scene_internal.h"
#include "scene_pager.h"
#include "suzu/render/scene_states.h"

namespace suzu::render {
namespace {

constexpr double kTurn = 6.283185307179586;

// 光斑、光环没有底色和自发光之分：染色乘在颜色上，加上的光超出颜色能表示的部分算进浓淡。返回浓淡的倍数
float Paint(Rgba& color, const ScenePose& pose) noexcept {
  const LinearColor &t = pose.tint, &g = pose.glow;
  if (t.r == 1.0f && t.g == 1.0f && t.b == 1.0f && !(g.r > 0.0f || g.g > 0.0f || g.b > 0.0f)) return 1.0f;
  const LinearColor c = ToLinear(color);
  const float r = std::max(0.0f, c.r * t.r + g.r), gr = std::max(0.0f, c.g * t.g + g.g), b = std::max(0.0f, c.b * t.b + g.b);
  const float most = std::max({1.0f, r, gr, b});
  const auto encode = [most](float v) {
    v /= most;
    return static_cast<uint8_t>(std::lround(255.0f * (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f)));
  };
  color = Rgba{encode(r), encode(gr), encode(b), color.a};
  return most;
}

// 有没有哪种样子会在画面里转
bool Turns(const ScenePartProps& p) noexcept {
  const auto any = [](const ScenePose& q) { return q.turn.z != 0.0f; };
  return (p.has_selected && any(p.selected)) || std::any_of(p.actions.begin(), p.actions.end(), [&](const SceneAction& a) { return a.on && any(a.pose); }) ||
         std::any_of(p.states.begin(), p.states.end(), [&](const ScenePartState& s) { return any(s.pose); });
}

// 拉长后的网格按大小缓存：渲染器靠指针判断模型变没变，不能每帧换新的
std::shared_ptr<const Mesh> Stretched(const std::shared_ptr<const Mesh>& mesh, const SceneStretch& how, float half_w, float half_h, bool lay) {
  struct Entry {
    std::shared_ptr<const Mesh> from, to;
    SceneStretch how{};
    float w = 0.0f, h = 0.0f;
    bool lay = false;
  };
  constexpr size_t kKeep = 48;
  thread_local std::vector<Entry> cache;
  for (size_t i = 0; i < cache.size(); ++i) {
    const Entry& e = cache[i];
    if (e.from != mesh || e.lay != lay || e.w != half_w || e.h != half_h || e.how.x != how.x || e.how.y != how.y || e.how.repeat != how.repeat || e.how.cut_x != how.cut_x || e.how.cut_y != how.cut_y) continue;
    std::rotate(cache.begin() + static_cast<std::ptrdiff_t>(i), cache.begin() + static_cast<std::ptrdiff_t>(i) + 1, cache.end());
    return cache.back().to;
  }
  if (cache.size() >= kKeep) cache.erase(cache.begin());
  cache.push_back(Entry{mesh, StretchMesh(*mesh, how, half_w, half_h, lay), how, half_w, half_h, lay});
  return cache.back().to;
}

void Fit(const SceneStretch& p, const RectF& at, float s, float& half_w, float& half_h) noexcept {
  if (p.x) half_w = std::max(1.0f, at.Width() * p.fit_x * 0.5f + p.pad_x * s);
  if (p.y) half_h = std::max(1.0f, at.Height() * p.fit_y * 0.5f + p.pad_y * s);
}

float Along(const RectF& r, float u) noexcept { return r.left + r.Width() * u; }
float Down(const RectF& r, float v) noexcept { return r.top + r.Height() * v; }

}  // namespace

float Wave(double t, float period, float phase) noexcept {
  return static_cast<float>(std::sin(std::fmod(t / period, 1.0) * kTurn + phase));
}
void Sway(const SceneMotion& m, double t, float& x, float& y) noexcept {
  if (!Moving(m)) return;
  x += m.x * Wave(t, m.period_s, m.phase_x);
  y += m.y * Wave(t, m.period_s, m.phase_y);
}
float Swing(const SceneMotion& m, double t) noexcept { return Moving(m) ? m.z * Wave(t, m.period_s, m.phase_z) : 0.0f; }
float Brightness(const ScenePulse& p, double t) noexcept { return Moving(p) ? 1.0f + p.amount * Wave(t, p.period_s, p.phase) : 1.0f; }
float Turned(float base, float speed, double t) noexcept { return static_cast<float>(std::fmod(base + static_cast<double>(speed) * t, kTurn)); }

Anchors::Anchors(const DisplayList& list, const SceneTheme& theme, float s) : selected(list.selected), home(list.highlight) {
  float lift = 0.0f;
  for (const DrawCommand& c : list.commands) {
    if (c.kind != DrawOpKind::kFillRoundedRect) continue;
    const bool panel = c.layer == RenderLayer::kPanelFill;
    if (!panel && (c.layer != RenderLayer::kHighlight || !c.selected)) continue;
    RectF r = c.rect;
    if (!panel) lift = SceneTextLift(theme, c, s), r.top -= lift, r.bottom -= lift;
    rect[panel ? 0 : 1] = r;
    has[panel ? 0 : 1] = true;
  }
  constexpr size_t kItem = static_cast<size_t>(SceneAnchor::kItem);
  for (size_t i = 0; i < list.cells.size(); ++i) {
    RectF r = list.cells[i];
    const bool on = static_cast<int>(i) == selected;
    if (!list.viewport.Empty() && ((r.left + r.right) * 0.5f < list.viewport.left || (r.left + r.right) * 0.5f > list.viewport.right)) r = RectF{};
    if (on) r.top -= lift, r.bottom -= lift;
    if (!r.Empty() && (on || !has[kItem])) rect[kItem] = r, has[kItem] = true;
    cells.push_back(r);
  }
  has[static_cast<size_t>(SceneAnchor::kPager)] = PagerCard(list, s, rect[static_cast<size_t>(SceneAnchor::kPager)]);
  home.top -= lift, home.bottom -= lift;
  if (!list.header.Empty()) rect[static_cast<size_t>(SceneAnchor::kHeader)] = list.header, has[static_cast<size_t>(SceneAnchor::kHeader)] = true;
}

void StretchedHalf(const SceneThemeModel& m, const RectF& at, float s, float& half_w, float& half_h) noexcept {
  if (!m.props.stretch.Active() || m.mesh == nullptr) return;
  MeshHalf(*m.mesh, half_w, half_h);
  half_w *= m.size * s * 0.5f, half_h *= m.size * s * 0.5f;
  Fit(m.props.stretch, at, s, half_w, half_h);
}

void SpriteHalf(const SceneThemeSprite& m, const RectF& at, float s, float& half_w, float& half_h) noexcept {
  half_w = static_cast<float>(m.art->width) * m.unit * s * 0.5f, half_h = static_cast<float>(m.art->height) * m.unit * s * 0.5f;
  Fit(m.props.stretch, at, s, half_w, half_h);
}

// 两边落在整格上
void PartPlacer::Snap(float& middle, float& half) const noexcept {
  const float a = std::round((middle - half) / cell_) * cell_, b = std::max(a + cell_, std::round((middle + half) / cell_) * cell_);
  middle = (a + b) * 0.5f, half = (b - a) * 0.5f;
}

PartPlacer::PartPlacer(const DisplayList& list, const Anchors& anchors, const SceneReactions* react, float scale, float cell, double t)
    : cell_(cell), list_(list), anchors_(anchors), react_(react != nullptr && react->Ready() ? react : nullptr), s_(scale), t_(t) {}

std::vector<RectF> PartPlacer::Rects(SceneAnchor a, const ScenePartProps& p) const {
  if (p.when != 0 && (p.when == 2) != list_.vertical) return {};
  if (a == SceneAnchor::kItem) return anchors_.cells;
  // 跟过去的部件一路上哪都可能到，留边按每个候选算
  if (a == SceneAnchor::kSelected && p.follow > 0.0f && !anchors_.cells.empty()) return anchors_.cells;
  return anchors_.Has(a) ? std::vector<RectF>{anchors_.Of(a)} : std::vector<RectF>{};
}

std::vector<PartPlacer::Spot> PartPlacer::Spots(SceneAnchor a, const ScenePartProps& p, int frames, float fps) const {
  std::vector<Spot> out;
  if (p.when != 0 && (p.when == 2) != list_.vertical) return out;
  const auto add = [&](RectF r, int cell, float level) {
    Spot spot{r, ScenePose{}, level > 0.0f};
    if (p.has_selected && level > 0.0f) spot.pose = BlendPose(p.selected, level);
    if (react_ != nullptr) spot.pose = Compose(spot.pose, react_->Acting(p, cell));
    if (!p.states.empty()) {
      const SceneStates* own = react_ != nullptr ? react_->States().get() : nullptr;
      const SceneStates::Look look = own != nullptr ? own->See(p, cell, frames, fps, t_) : SceneStates::Rest(p, frames, fps, t_);
      spot.pose = Compose(spot.pose, look.pose), spot.frame = look.frame;
    }
    out.push_back(spot);
  };
  if (a == SceneAnchor::kItem) {
    for (size_t i = 0; i < anchors_.cells.size(); ++i) {
      const int cell = static_cast<int>(i);
      if (anchors_.cells[i].Empty()) continue;
      add(anchors_.cells[i], cell, react_ != nullptr ? react_->Level(cell, p.ease) : cell == anchors_.selected ? 1.0f : 0.0f);
    }
  } else if (anchors_.Has(a)) {
    RectF r = anchors_.Of(a);
    if (a == SceneAnchor::kSelected && p.follow > 0.0f && react_ != nullptr && anchors_.selected >= 0) {
      const RectF from = react_->Followed(p.follow, p.actions[static_cast<size_t>(SceneEvent::kSelect)].feel);
      const RectF& cell = list_.cells[static_cast<size_t>(anchors_.selected)];
      const RectF& home = anchors_.home;  // 选中框自己可能也在滑，从它停稳的地方算
      if (!from.Empty()) r = RectF{home.left + from.left - cell.left, home.top + from.top - cell.top, home.right + from.right - cell.right, home.bottom + from.bottom - cell.bottom};
    }
    add(r, -1, a == SceneAnchor::kSelected ? 1.0f : 0.0f);
  }
  return out;
}

void PartPlacer::Lights(const SceneTheme& theme, Scene& out, std::vector<SceneLight>& widest) const {
  for (const SceneThemeLight& l : theme.lights) {
    for (const Spot& at : Spots(l.anchor, l.props)) {
      SceneLight o{};
      const ScenePose& p = at.pose;
      float u = l.u, v = l.v;
      Sway(l.motion, t_, u, v);
      o.position = Vec3{Along(at.rect, u) + p.dx * s_, Down(at.rect, v) + p.dy * s_, l.z * s_};
      const float w = l.width * s_ * 0.5f, h = l.height * s_ * 0.5f, k = Brightness(l.pulse, t_) * p.bright;
      o.half_w = w * p.scale * p.squash.x, o.half_h = h * p.scale * p.squash.y;
      // 熄灭了也留着：一盏灯都没有时，画面会改按天光算
      const auto shine = [&](float c, float tint, float glow) { return std::max(0.0f, c * tint * k + glow) * p.opacity; };
      o.color = LinearColor{shine(l.color.r, p.tint.r, p.glow.r), shine(l.color.g, p.tint.g, p.glow.g), shine(l.color.b, p.tint.b, p.glow.b)};
      o.selected = l.anchor == SceneAnchor::kSelected, o.shadow = l.shadow;
      out.lights.push_back(o);
      const float most = l.props.Grow();
      o.half_w = w * most, o.half_h = h * most;
      widest.push_back(o);
    }
  }
}

void PartPlacer::Models(const SceneTheme& theme, Scene& out) const {
  for (const SceneThemeModel& m : theme.models) {
    for (const Spot& at : Spots(m.anchor, m.props)) {
      SceneModel o{};
      o.x = Along(at.rect, m.u), o.y = Down(at.rect, m.v);
      bool back = false;
      AlongRoute(m.props.route, at.rect, s_, t_, o.x, o.y, back);
      float dx = m.offset_x + at.pose.dx, dy = m.offset_y + at.pose.dy;
      Sway(m.motion, t_, dx, dy);
      o.x += dx * s_;
      o.y += dy * s_;
      const auto turn = [&](float base, float speed) { return Turned(base, speed, t_); };
      o.mesh = m.mesh;
      o.radius = m.size * s_ * 0.5f;
      if (m.props.stretch.Active() && m.mesh != nullptr && o.radius > 0.0f) {
        float w = 0.0f, h = 0.0f;
        StretchedHalf(m, at.rect, s_, w, h);
        if (cell_ > 0.0f) Snap(o.x, w), Snap(o.y, h);
        o.mesh = Stretched(m.mesh, m.props.stretch, w / o.radius, h / o.radius, m.texture_lay);
        o.tight = true;
      }
      o.radius *= at.pose.scale;
      const Vec3 &a = m.squash, &b = at.pose.squash;
      o.squash = Vec3{a.x * b.x, a.y * b.y, a.z * b.z}, o.bend_x = m.bend_x + at.pose.bend_x, o.bend_z = m.bend_z + at.pose.bend_z, o.perspective = m.perspective;
      o.tight = o.tight || Deformed(o);
      const Vec3& add = at.pose.turn;
      o.rotation = Vec3{turn(m.rotation.x + add.x, m.spin.x), turn(m.rotation.y + add.y + (back && m.props.route.flip ? 3.1415927f : 0.0f), m.spin.y), turn(m.rotation.z + add.z, m.spin.z)};
      o.z = m.z + Swing(m.motion, t_);
      const float pulse = Brightness(m.light.pulse, t_);
      o.shadow = m.shadow * at.pose.opacity, o.lift = kModelLift * s_, o.gem = m.gem, o.relief = m.texture_relief, o.refract = m.refract, o.lit = m.lit, o.react = m.react, o.bloom = m.bloom * pulse * at.pose.bright;
      o.bright = at.pose.bright, o.opacity = at.pose.opacity, o.tint = at.pose.tint, o.glow = at.pose.glow;
      if (o.opacity <= 0.0f || o.radius <= 0.0f) continue;
      AddModelGlow(m.light, o, s_, pulse * at.pose.bright * at.pose.opacity, out.glows);
      out.models.push_back(std::move(o));
    }
  }
}

void PartPlacer::Sprites(const SceneTheme& theme, Scene& out) const {
  for (const SceneThemeSprite& m : theme.sprites) {
    const size_t frames = m.art->frames.size();
    for (const Spot& at : Spots(m.anchor, m.props, static_cast<int>(frames), m.fps)) {
      SceneSprite o{};
      o.art = m.art;
      o.frame = !m.props.states.empty() ? at.frame : m.fps > 0.0f ? static_cast<int>(std::fmod(t_ * m.fps, static_cast<double>(frames))) : 0;
      o.x = Along(at.rect, m.u), o.y = Down(at.rect, m.v);
      bool back = false;
      AlongRoute(m.props.route, at.rect, s_, t_, o.x, o.y, back);
      float dx = m.offset_x + at.pose.dx, dy = m.offset_y + at.pose.dy;
      Sway(m.motion, t_, dx, dy);
      o.x += dx * s_, o.y += dy * s_;
      SpriteHalf(m, at.rect, s_, o.half_w, o.half_h);
      if (cell_ > 0.0f && m.props.stretch.x) Snap(o.x, o.half_w);
      if (cell_ > 0.0f && m.props.stretch.y) Snap(o.y, o.half_h);
      o.half_w *= at.pose.scale * at.pose.squash.x, o.half_h *= at.pose.scale * at.pose.squash.y, o.unit = m.unit * s_ * at.pose.scale;
      const SceneStretch& p = m.props.stretch;
      const auto cut = [](const std::array<float, 2>& c, int n) {
        const int a = std::clamp(static_cast<int>(std::lround(c[0] * static_cast<float>(n))), 0, n - 1);
        return std::array<int, 2>{a, std::clamp(static_cast<int>(std::lround(c[1] * static_cast<float>(n))), a + 1, n)};
      };
      o.stretch_x = p.x, o.stretch_y = p.y, o.repeat = p.repeat;
      o.cut_x = cut(p.cut_x, m.art->width), o.cut_y = cut(p.cut_y, m.art->height);
      o.angle = at.pose.turn.z, o.flip = back && m.props.route.flip;
      o.opacity = m.opacity * at.pose.opacity, o.bright = at.pose.bright, o.tint = at.pose.tint, o.glow = at.pose.glow, o.bloom = m.bloom * at.pose.bright;
      o.z = m.z + Swing(m.motion, t_);
      if (o.opacity > 0.0f && o.half_w > 0.0f && o.half_h > 0.0f) out.sprites.push_back(std::move(o));
    }
  }
  std::stable_sort(out.sprites.begin(), out.sprites.end(), [](const SceneSprite& a, const SceneSprite& b) { return a.z < b.z; });
}

void PartPlacer::Rings(const SceneTheme& theme, Scene& out) const {
  for (const SceneThemeRing& t : theme.rings) {
    for (const Spot& at : Spots(t.anchor, t.props)) {
      const ScenePose& p = at.pose;
      SceneRing r = t.ring;
      r.x = Along(at.rect, t.u) + p.dx * s_, r.y = Down(at.rect, t.v) + p.dy * s_;
      r.rx = at.rect.Width() * t.half_u * p.scale * p.squash.x, r.ry = at.rect.Height() * t.half_v * p.scale * p.squash.y;
      for (float* v : {&r.width, &r.radial, &r.glow}) *v *= s_ * p.scale;
      r.tilt += p.turn.z;
      r.start = Turned(r.start, t.speed, t_);
      r.z = t.z;
      const float k = Paint(r.color, p) * p.bright * p.opacity;
      r.back = std::min(1.0f, r.back * k), r.front = std::min(1.0f, r.front * k), r.bloom *= p.bright;
      r.shadow = t.shadow * p.opacity, r.lift = kRingReach * s_;
      if (p.opacity <= 0.0f || p.scale <= 0.0f) continue;
      AddRingGlows(t.light, r, s_, Brightness(t.light.pulse, t_) * p.bright * p.opacity, !out.models.empty(), out.glows);
      out.rings.push_back(r);
    }
  }
}

void PartPlacer::Halos(const SceneTheme& theme, Scene& out) const {
  for (const SceneThemeHalo& t : theme.halos) {
    for (const Spot& at : Spots(t.anchor, t.props)) {
      SceneHalo h{};
      h.x = Along(at.rect, t.u), h.y = Down(at.rect, t.v);
      float dx = t.offset_x + at.pose.dx, dy = t.offset_y + at.pose.dy;
      Sway(t.motion, t_, dx, dy);
      h.x += dx * s_;
      h.y += dy * s_;
      h.rx = (t.size > 0.0f ? t.size * 0.5f * s_ : at.rect.Width() * t.half_u) * at.pose.scale;
      h.ry = (t.size > 0.0f ? t.size * 0.5f * s_ : at.rect.Height() * t.half_v) * at.pose.scale;
      h.color = t.color;
      h.z = t.z + Swing(t.motion, t_);
      h.opacity = std::min(1.0f, t.opacity * Brightness(t.pulse, t_) * at.pose.opacity * at.pose.bright);
      h.opacity = std::min(1.0f, h.opacity * Paint(h.color, at.pose));
      h.moving = Moving(t.motion) || Moving(t.pulse) || t.props.Reacts();
      h.selected = t.anchor == SceneAnchor::kSelected;
      if (h.rx > 0.0f && h.ry > 0.0f) out.halos.push_back(h);
    }
  }
}

void PartPlacer::Reach(const SceneTheme& theme, const std::function<void(float, float, float, float)>& include) const {
  const auto put = [&](const RectF& at, const auto& m, float rx, float ry) {
    // 沿路线走的，四条边上哪都可能到
    const bool walks = m.props.route.along != SceneRoute::Along::kNone;
    const float l = walks ? at.left : Along(at, m.u), r = walks ? at.right : l, t = walks ? at.top : Down(at, m.v), b = walks ? at.bottom : t;
    rx += std::fabs(m.motion.x) * s_ + m.props.ReachX() * s_, ry += std::fabs(m.motion.y) * s_ + m.props.ReachY() * s_;
    include(l + m.offset_x * s_ - rx, t + m.offset_y * s_ - ry, r + m.offset_x * s_ + rx, b + m.offset_y * s_ + ry);
  };
  for (const SceneThemeModel& m : theme.models) {
    for (const RectF& at : Rects(m.anchor, m.props)) {
      if (at.Empty()) continue;
      float w = m.size * s_ * 0.5f, h = w;
      StretchedHalf(m, at, s_, w, h);
      if (m.props.stretch.Active() && (Turns(m.props) || m.rotation.z != 0.0f || m.spin.z != 0.0f)) w = h = std::sqrt(w * w + h * h);
      const bool bends = m.bend_x != 0.0f || m.bend_z != 0.0f || m.props.Bends();
      const float spill = m.bloom > 0.0f ? kBloomSpill * s_ : 0.0f, k = m.props.Grow() * std::max({m.squash.x, m.squash.y, m.squash.z, 1.0f}) * (bends ? 1.6f : 1.0f) / std::max(0.4f, 1.0f - m.perspective * 0.6f);
      put(at, m, w * k + spill, h * k + spill);
    }
  }
  for (const SceneThemeSprite& m : theme.sprites) {
    for (const RectF& at : Rects(m.anchor, m.props)) {
      if (at.Empty()) continue;
      float w = 0.0f, h = 0.0f;
      SpriteHalf(m, at, s_, w, h);
      if (Turns(m.props)) w = h = std::sqrt(w * w + h * h);
      const float spill = (m.bloom > 0.0f ? kBloomSpill * s_ : 0.0f) + 1.0f, k = m.props.Grow();
      put(at, m, w * k + spill, h * k + spill);
    }
  }
  for (const SceneThemeRing& t : theme.rings) {
    for (const RectF& at : Rects(t.anchor, t.props)) {
      if (at.Empty()) continue;
      const float k = t.props.Grow();
      SceneRing r = t.ring;
      r.rx = at.Width() * t.half_u * k, r.ry = at.Height() * t.half_v * k;
      for (float* v : {&r.width, &r.radial, &r.glow}) *v *= s_ * k;
      if (Turns(t.props)) r.rx = r.ry = std::max(r.rx, r.ry);
      const RectF b = SceneRingBounds(r, t.speed != 0.0f || t.props.Reacts());
      const float x = Along(at, t.u), y = Down(at, t.v), dx = t.props.ReachX() * s_, dy = t.props.ReachY() * s_;
      include(x + b.left - dx, y + b.top - dy, x + b.right + dx, y + b.bottom + dy);
    }
  }
  for (const SceneThemeHalo& t : theme.halos) {
    for (const RectF& at : Rects(t.anchor, t.props)) {
      if (at.Empty()) continue;
      const float k = t.props.Grow();
      put(at, t, (t.size > 0.0f ? t.size * 0.5f * s_ : at.Width() * t.half_u) * k, (t.size > 0.0f ? t.size * 0.5f * s_ : at.Height() * t.half_v) * k);
    }
  }
}

}  // namespace suzu::render
