// 粒子的轨迹、触发和绘制
#include "suzu/render/scene_particles.h"

#include <algorithm>
#include <cmath>

#include "scene_anchor.h"
#include "scene_glow.h"
#include "scene_linear.h"
#include "suzu/render/scene_motion.h"

namespace suzu::render {
namespace {

using Along = SceneRoute::Along;
constexpr float kTurn = 6.2831853f;
constexpr float kMostX = 160.0f, kMostY = 110.0f;  // 离出生处最远飞多远，dp。窗口不会被撑得太大
constexpr float kEdge = 12.0f;                     // 到这个范围的边上时淡出，dp
constexpr float kTextEdge = 5.0f;                  // 离文字多近开始淡掉，dp
constexpr size_t kMaxBursts = 32, kMaxPlaces = 24;

// 同一个编号总是得到同一串数
struct Dice {
  uint64_t state;
  explicit Dice(uint64_t key) noexcept : state(key) {}
  float Next() noexcept {  // [0, 1)
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return static_cast<float>((z ^ (z >> 31)) >> 40) / 16777216.0f;
  }
  float In(const std::array<float, 2>& r) noexcept { return r[0] + (r[1] - r[0]) * Next(); }
};
uint64_t Key(int seed, uint64_t batch, uint64_t index) noexcept {
  return Dice(Dice(static_cast<uint64_t>(seed) * 0x9E3779B97F4A7C15ull ^ batch).state * 0xD1B54A32D192ED03ull ^ index).state * 0x2545F4914F6CDD1Dull;
}

float Lerp(float a, float b, float k) noexcept { return a + (b - a) * k; }

// 阻力与速度成正比时走了多远：前一个乘初速，后一个乘重力
struct Travel {
  float v, g;
  Travel(float drag, float t) noexcept {
    if (drag < 1e-3f) v = t, g = 0.5f * t * t;
    else v = (1.0f - std::exp(-drag * t)) / drag, g = (t - v) / drag;
  }
};

// 各条边朝外的方向，上右下左
constexpr std::array<float, 4> kOut{-1.5707963f, 0.0f, 1.5707963f, 3.1415927f};
bool Uses(Along side, int i) noexcept {
  switch (side) {
    case Along::kTop: return i == 0;
    case Along::kRight: return i == 1;
    case Along::kBottom: return i == 2;
    case Along::kLeft: return i == 3;
    default: return true;
  }
}

// 出生的地方，以及边的外侧朝哪
struct Start {
  float x = 0.0f, y = 0.0f, out = 0.0f;
};
Start StartAt(const SceneThemeParticles& m, const RectF& r, float s, Dice& dice) noexcept {
  const float a = dice.Next(), b = dice.Next(), w = r.Width(), h = r.Height();
  Start o;
  if (m.from == ParticleFrom::kEdge) {
    const std::array<float, 4> length{w, h, w, h};
    float all = 0.0f;
    for (int i = 0; i < 4; ++i) all += Uses(m.side, i) ? length[static_cast<size_t>(i)] : 0.0f;
    float d = a * all;
    int at = -1;
    for (int i = 0; i < 4; ++i) {
      if (!Uses(m.side, i)) continue;
      at = i;
      if (d < length[static_cast<size_t>(i)]) break;
      d -= length[static_cast<size_t>(i)];
    }
    d = std::min(d, length[static_cast<size_t>(at)]);
    o.x = at == 1 ? r.right : at == 3 ? r.left : r.left + d;
    o.y = at == 0 ? r.top : at == 2 ? r.bottom : r.top + d;
    o.out = kOut[static_cast<size_t>(at)];
  } else {
    o.x = r.left + w * m.u, o.y = r.top + h * m.v;
    if (m.from == ParticleFrom::kSpan) o.x += w * m.span_u * (a - 0.5f), o.y += h * m.span_v * (b - 0.5f);
  }
  o.x += m.offset_x * s, o.y += m.offset_y * s;
  return o;
}
// 出生处的范围
RectF StartBox(const SceneThemeParticles& m, const RectF& r, float s) noexcept {
  RectF o = r;
  if (m.from == ParticleFrom::kEdge) {
    if (m.side == Along::kTop) o.bottom = r.top;
    if (m.side == Along::kBottom) o.top = r.bottom;
    if (m.side == Along::kLeft) o.right = r.left;
    if (m.side == Along::kRight) o.left = r.right;
  } else {
    const bool span = m.from == ParticleFrom::kSpan;
    const float x = r.left + r.Width() * m.u, y = r.top + r.Height() * m.v;
    const float hw = span ? r.Width() * m.span_u * 0.5f : 0.0f, hh = span ? r.Height() * m.span_v * 0.5f : 0.0f;
    o = RectF{x - hw, y - hh, x + hw, y + hh};
  }
  return RectF{o.left + m.offset_x * s, o.top + m.offset_y * s, o.right + m.offset_x * s, o.bottom + m.offset_y * s};
}

Rgba ColorAt(const ColorRamp& r, float t) noexcept {
  if (r.count <= 0) return Rgba{255, 255, 255, 255};
  if (r.count == 1) return r.color[0];
  size_t i = 0;
  while (static_cast<int>(i) < r.count - 2 && t >= r.at[i + 1]) ++i;
  const float span = r.at[i + 1] - r.at[i], k = span > 0.0f ? Sat((t - r.at[i]) / span) : 1.0f;
  const auto mix = [k](uint8_t a, uint8_t b) { return static_cast<uint8_t>(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * k + 0.5f); };
  const Rgba &a = r.color[i], &b = r.color[i + 1];
  return Rgba{mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), 255};
}

// 出生了 age 秒的一个。寿命已尽或看不见时返回 false
bool Fly(const SceneThemeParticles& m, const RectF& rect, uint64_t key, float age, float s, SceneParticle& o) noexcept {
  Dice dice(key);
  const float life = dice.In(m.life), t = age / life;
  if (!(age >= 0.0f) || t >= 1.0f) return false;
  const Start from = StartAt(m, rect, s, dice);
  const float speed = dice.In(m.speed), angle = (m.outward && m.from == ParticleFrom::kEdge ? from.out : 0.0f) + m.direction + (dice.Next() - 0.5f) * m.spread;
  const float vx = std::cos(angle) * speed, vy = std::sin(angle) * speed;
  const Travel go(m.drag, age);
  const float phase = dice.Next(), dx = vx * go.v, dy = vy * go.v + m.gravity * go.g;
  const float swing = m.sway > 0.0f ? m.sway * std::sin((age / m.sway_period + phase) * kTurn) : 0.0f;
  o.x = from.x + (dx + swing) * s, o.y = from.y + dy * s;
  const float half = dice.In(m.size) * Lerp(m.scale[0], m.scale[1], t) * 0.5f * s;
  const float turn = dice.In(m.spin), pick = dice.Next(), start = dice.Next();
  o.half_w = o.half_h = half;
  const bool free = m.spin[0] != 0.0f || m.spin[1] != 0.0f || m.tumble > 0.0f;
  o.angle = free ? start * kTurn + turn * age : 0.0f;
  if (m.tumble > 0.0f) o.half_h *= 0.25f + 0.75f * std::fabs(std::cos((age * m.tumble + pick) * kTurn));
  if (m.shape == ParticleShape::kSpark) {
    const float slow = std::exp(-m.drag * age), nx = vx * slow, ny = vy * slow + m.gravity * go.v, now = std::sqrt(nx * nx + ny * ny);
    o.angle = std::atan2(ny, nx), o.half_w = std::max(half, now * m.trail * 0.5f * s);
  }
  if (m.shape == ParticleShape::kPicture && m.art != nullptr) {
    const float n = static_cast<float>(m.art->frames.size());
    o.frame = static_cast<int>(m.fps > 0.0f ? std::fmod(age * m.fps + pick * n, n) : pick * n);
    const float w = static_cast<float>(m.art->width), h = static_cast<float>(m.art->height), most = std::max(w, h);
    o.half_w *= w / most, o.half_h *= h / most;
  }
  o.color = m.vary && m.colors.count > 1 ? m.colors.color[static_cast<size_t>(pick * static_cast<float>(m.colors.count))] : ColorAt(m.colors, t);
  float k = m.opacity;
  if (m.fade[0] > 0.0f) k *= Sat(t / m.fade[0]);
  if (m.fade[1] > 0.0f) k *= Sat((1.0f - t) / m.fade[1]);
  if (m.twinkle > 0.0f) k *= 1.0f - m.twinkle * (0.5f + 0.5f * std::sin((age * (2.0f + 2.0f * phase) + start) * kTurn));
  // 飞到范围的边上渐渐消失
  const RectF box = StartBox(m, rect, s);
  const std::array<float, 4> left{o.x - box.left - m.reach.left * s, o.y - box.top - m.reach.top * s, box.right + m.reach.right * s - o.x, box.bottom + m.reach.bottom * s - o.y};
  for (size_t i = 0; i < 4; ++i) k *= m.cut[i] ? Sat((left[i] - half) / (kEdge * s)) : 1.0f;
  o.opacity = k;
  return k > 0.004f && o.half_w > 0.05f && o.half_h > 0.05f;
}

struct Born {
  double age = 0.0;  // 粒子自己的秒数
  uint64_t key = 0;
  const RectF* rect = nullptr;
};

// 一种形状在 (x, y) 处盖住多少，长度为像素，已经转正
float Inside(ParticleShape shape, float x, float y, float w, float h) noexcept {
  const float ax = std::fabs(x), ay = std::fabs(y), least = std::min(w, h);
  switch (shape) {
    case ParticleShape::kSquare: return Sat(0.5f - std::max(ax - w, ay - h));
    case ParticleShape::kSpark: {  // 头粗尾细，尾巴渐渐淡掉
      const float t = Sat(x / (2.0f * w) + 0.5f), half = h * (0.3f + 0.7f * t);
      return Sat(0.5f - (ay - half)) * Sat(0.5f - (ax - w)) * std::min(1.0f, half * 2.0f) * t;
    }
    case ParticleShape::kStar: {  // 四个尖
      const float u = std::sqrt(ax / w) + std::sqrt(ay / h);
      return Sat(0.5f - (u * u - 1.0f) * least * 0.45f);
    }
    case ParticleShape::kPetal: {  // 一头尖，另一头有个缺口
      const float u = x / w, half = h * std::sqrt(std::max(0.0f, 1.0f - u * u)) * (0.72f + 0.28f * u);
      const float notch = (u - 0.72f - 0.9f * ay / h) * w;
      return Sat(0.5f - std::max(ay - half, notch * 0.75f));
    }
    default: {
      const float u = std::sqrt(x * x / (w * w) + y * y / (h * h));
      return Sat(0.5f - (u - 1.0f) * least);
    }
  }
}

}  // namespace

void SceneThemeParticles::Measure() noexcept {
  RectF far{};
  const auto add = [&far](float x, float y) { far = RectF{std::min(far.left, x), std::min(far.top, y), std::max(far.right, x), std::max(far.bottom, y)}; };
  constexpr int kTimes = 12, kAngles = 24;
  for (int i = 1; i <= kTimes; ++i) {
    const Travel go(drag, life[1] * static_cast<float>(i) / static_cast<float>(kTimes));
    for (int side = 0; side < 4; ++side) {
      const bool edge = outward && from == ParticleFrom::kEdge;
      if (edge ? !Uses(this->side, side) : side > 0) continue;
      for (int j = 0; j <= kAngles; ++j) {
        const float a = (edge ? kOut[static_cast<size_t>(side)] : 0.0f) + direction + (static_cast<float>(j) / static_cast<float>(kAngles) - 0.5f) * spread;
        for (const float v : speed) add(std::cos(a) * v * go.v, std::sin(a) * v * go.v + gravity * go.g);
      }
    }
  }
  // 火花条可能比本身的大小长得多
  const float body = size[1] * std::max({scale[0], scale[1], 0.0f}) * 0.71f + (shape == ParticleShape::kSpark ? (speed[1] + std::fabs(gravity) * life[1]) * trail * 0.5f : 0.0f) + 1.0f;
  const float x = std::min(body, 40.0f) + sway, y = std::min(body, 40.0f);
  cut = {far.left - x < -kMostX, far.top - y < -kMostY, far.right + x > kMostX, far.bottom + y > kMostY};
  reach = RectF{std::max(far.left - x, -kMostX), std::max(far.top - y, -kMostY), std::min(far.right + x, kMostX), std::min(far.bottom + y, kMostY)};
}

bool SceneSparks::Step(const Place& now, const SceneTheme& theme, unsigned cues, bool fresh, bool still) {
  still_ = still;
  if (fresh || still || (!places_.empty() && now.at < places_.back().at)) Rest();
  if (still) return false;
  float longest = 0.0f;
  std::array<float, kParticleCues> tail{};
  for (const SceneThemeParticles& m : theme.particles) {
    if (!(m.pace > 0.0f)) continue;
    longest = std::max(longest, m.life[1] / m.pace);
    for (size_t i = 0; i < kParticleCues; ++i) tail[i] = m.burst[i] > 0.0f ? std::max(tail[i], (m.life[1] + m.over) / m.pace) : tail[i];
  }
  const auto same = [](const Place& p, const Place& now) {
    for (size_t i = 0; i < p.rect.size(); ++i) {
      const RectF &a = p.rect[i], &b = now.rect[i];
      if (p.has[i] != now.has[i] || std::fabs(a.left - b.left) + std::fabs(a.top - b.top) + std::fabs(a.right - b.right) + std::fabs(a.bottom - b.bottom) > 0.5f) return false;
    }
    return true;
  };
  const bool moved = places_.empty() || !same(places_.back(), now);
  if (moved) places_.push_back(now);
  while (places_.size() > 1 && (places_.size() > kMaxPlaces || now.at - places_[1].at > longest)) places_.erase(places_.begin());
  bursts_.erase(std::remove_if(bursts_.begin(), bursts_.end(), [&](const Burst& b) { return now.at - b.place.at >= tail[static_cast<size_t>(b.cue)]; }), bursts_.end());
  if (moved) {
    reached_ = places_;
    for (const Burst& b : bursts_) {
      if (std::none_of(reached_.begin(), reached_.end(), [&](const Place& p) { return same(p, b.place); })) reached_.push_back(b.place);
    }
  }
  for (size_t i = 0; i < kParticleCues; ++i) {
    if ((cues >> i & 1u) != 0 && tail[i] > 0.0f) bursts_.push_back(Burst{now, static_cast<ParticleCue>(i), next_++});
  }
  if (bursts_.size() > kMaxBursts) bursts_.erase(bursts_.begin(), bursts_.end() - static_cast<std::ptrdiff_t>(kMaxBursts));
  return !bursts_.empty();
}

bool SceneReactions::Scatter(const DisplayList& list, const SceneTheme& theme, float s) {
  if (sparks_ == nullptr) sparks_ = std::make_shared<SceneSparks>();
  const Anchors at(list, theme, s);
  return sparks_->Step(SceneSparks::Place{now_, at.rect, at.has}, theme, cues_, fresh_, still_);
}

void PartPlacer::Particles(const SceneTheme& theme, Scene& out) const {
  const SceneSparks* sparks = react_ != nullptr ? react_->Sparks() : nullptr;
  if (theme.particles.empty() || (sparks != nullptr && sparks->Still())) return;
  std::vector<std::vector<Born>> all(theme.particles.size());
  size_t total = 0;
  for (size_t i = 0; i < all.size(); ++i) {
    const SceneThemeParticles& m = theme.particles[i];
    const size_t anchor = static_cast<size_t>(m.anchor);
    if (!m.Shown(list_.vertical)) continue;
    std::vector<Born>& born = all[i];
    const double pace = static_cast<double>(m.pace);
    if (m.rate > 0.0f) {
      // 第 n 个在 n / rate 前后出生，从新到旧数
      const double rate = static_cast<double>(m.rate), now = t_ * pace;
      const int64_t last = static_cast<int64_t>(std::floor(now * rate)), first = last - static_cast<int64_t>(std::ceil(static_cast<double>(m.life[1]) * rate)) - 1;
      for (int64_t n = last; n >= first && born.size() < kMaxParticles; --n) {
        const uint64_t key = Key(m.seed, 0, static_cast<uint64_t>(n));
        const double at = (static_cast<double>(n) + static_cast<double>(Dice(~key).Next())) / rate;
        if (at > now || now - at >= static_cast<double>(m.life[1])) continue;
        const SceneSparks::Place* place = nullptr;
        if (sparks != nullptr) {
          for (const SceneSparks::Place& p : sparks->Places()) {
            if (place == nullptr || p.at <= at / pace) place = &p;
          }
        }
        if (place != nullptr ? place->has[anchor] : anchors_.has[anchor]) born.push_back(Born{now - at, key, place != nullptr ? &place->rect[anchor] : &anchors_.rect[anchor]});
      }
    }
    if (sparks != nullptr) {
      for (auto b = sparks->Bursts().rbegin(); b != sparks->Bursts().rend(); ++b) {
        const int count = static_cast<int>(m.burst[static_cast<size_t>(b->cue)]);
        if (count <= 0 || !b->place.has[anchor]) continue;
        const double age = (t_ - b->place.at) * pace;
        for (int n = count - 1; n >= 0; --n) {
          const double later = static_cast<double>(m.over) * n / count;
          if (age >= later) born.push_back(Born{age - later, Key(m.seed, static_cast<uint64_t>(b->id) + 1, static_cast<uint64_t>(n)), &b->place.rect[anchor]});
        }
      }
    }
    // 短命的已经消失，不占名额
    born.erase(std::remove_if(born.begin(), born.end(), [&](const Born& b) { return b.age >= static_cast<double>(Dice(b.key).In(m.life)); }), born.end());
    std::stable_sort(born.begin(), born.end(), [](const Born& a, const Born& b) { return a.age > b.age; });
    total += born.size();
  }
  if (total > kMaxParticles) {
    std::vector<double> ages;
    ages.reserve(total);
    for (const auto& born : all) for (const Born& b : born) ages.push_back(b.age);
    std::nth_element(ages.begin(), ages.begin() + static_cast<std::ptrdiff_t>(kMaxParticles - 1), ages.end());
    const double oldest = ages[kMaxParticles - 1];
    size_t spare = kMaxParticles - static_cast<size_t>(std::count_if(ages.begin(), ages.end(), [&](double a) { return a < oldest; }));
    for (auto& born : all) {
      born.erase(std::remove_if(born.begin(), born.end(), [&](const Born& b) { return b.age > oldest || (b.age == oldest && (spare == 0 || spare-- == 0)); }), born.end());
    }
  }

  std::vector<RectF> text;
  for (const DrawCommand& c : total > 0 ? list_.commands : std::vector<DrawCommand>{}) {
    if (c.kind != DrawOpKind::kDrawText && c.kind != DrawOpKind::kDrawMarker) continue;
    const float lift = SceneTextLift(theme, c, s_);
    text.push_back(RectF{c.rect.left, c.rect.top - lift, c.rect.right, c.rect.bottom - lift});
  }
  for (size_t i = 0; i < all.size(); ++i) {
    const SceneThemeParticles& m = theme.particles[i];
    SceneParticles g;
    g.shape = m.shape, g.art = m.art, g.tint = m.colors.count > 0, g.soft = m.soft, g.hollow = m.hollow, g.bloom = m.bloom, g.z = m.z;
    for (const Born& b : all[i]) {
      SceneParticle p;
      if (!Fly(m, *b.rect, b.key, static_cast<float>(b.age), s_, p)) continue;
      if (m.clear_text > 0.0f) {
        float near = 1e9f;
        for (const RectF& r : text) {
          const float dx = std::max({r.left - p.x, p.x - r.right, 0.0f}), dy = std::max({r.top - p.y, p.y - r.bottom, 0.0f});
          near = std::min(near, dx * dx + dy * dy);
        }
        const float gap = std::sqrt(near) - std::min(p.half_w, p.half_h) * 0.5f;
        p.opacity *= 1.0f - m.clear_text * (1.0f - Sat(gap / (kTextEdge * s_)));
      }
      if (p.opacity > 0.004f) g.all.push_back(p);
    }
    if (!g.all.empty()) out.particles.push_back(std::move(g));
  }
  std::stable_sort(out.particles.begin(), out.particles.end(), [](const SceneParticles& a, const SceneParticles& b) { return a.z < b.z; });
}

void PartPlacer::ParticleReach(const SceneTheme& theme, const std::function<void(float, float, float, float)>& include) const {
  const SceneSparks* sparks = react_ != nullptr ? react_->Sparks() : nullptr;
  if (sparks != nullptr && sparks->Still()) return;
  for (const SceneThemeParticles& m : theme.particles) {
    if (!m.Shown(list_.vertical)) continue;
    const size_t anchor = static_cast<size_t>(m.anchor);
    const float spill = (m.bloom > 0.0f ? kBloomSpill * s_ : 0.0f) + 1.0f;
    const auto put = [&](const RectF& rect, bool has) {
      if (!has) return;
      const RectF b = StartBox(m, rect, s_);
      include(b.left + m.reach.left * s_ - spill, b.top + m.reach.top * s_ - spill, b.right + m.reach.right * s_ + spill, b.bottom + m.reach.bottom * s_ + spill);
    };
    put(anchors_.rect[anchor], anchors_.has[anchor]);
    // 矩形变小了，原来那里飞出去的还没消失完
    if (sparks != nullptr) for (const SceneSparks::Place& p : sparks->Reached()) put(p.rect[anchor], p.has[anchor]);
  }
}

template <class P>
void SceneRenderer::DrawParticles(const Scene& s, const SceneParticles& g, bool front, std::vector<P>& out) {
  const bool picture = g.shape == ParticleShape::kPicture && g.art != nullptr, lights = g.bloom > 0.0f && bright_w_ > 0;
  std::vector<Ink<P>> inks;
  std::vector<LinearColor> palette;
  for (const SceneParticle& p : g.all) {
    const float cs = std::cos(p.angle), sn = std::sin(p.angle), w = p.half_w, h = p.half_h, least = std::min(w, h);
    const float rx = std::fabs(cs) * w + std::fabs(sn) * h + 0.5f, ry = std::fabs(sn) * w + std::fabs(cs) * h + 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(p.x - rx))), x1 = std::min(s.width, static_cast<int>(std::ceil(p.x + rx)));
    const int y0 = std::max(0, static_cast<int>(std::floor(p.y - ry))), y1 = std::min(s.height, static_cast<int>(std::ceil(p.y + ry)));
    if (x0 >= x1 || y0 >= y1) continue;
    touched_.Add(Box{x0, y0, x1, y1});
    if (inks.empty() || !picture || g.tint) {
      inks.clear(), palette.clear();
      const size_t n = picture ? g.art->palette.size() : 1;
      for (size_t i = 0; i < n; ++i) {
        Rgba c = picture ? g.art->palette[i] : p.color;
        if (picture && g.tint) c = Rgba{static_cast<uint8_t>(c.r * p.color.r / 255), static_cast<uint8_t>(c.g * p.color.g / 255), static_cast<uint8_t>(c.b * p.color.b / 255), 255};
        inks.push_back(Dye<P>(c, g.bloom)), palette.push_back(ToLinear(c));
      }
    }
    const std::vector<uint8_t>* frame = picture ? &g.art->frames[static_cast<size_t>(p.frame) % g.art->frames.size()] : nullptr;
    const float soft = g.soft * least, wall = std::max(1.0f, least * 0.16f);
    for (int y = y0; y < y1; ++y) {
      P* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x0)) * kSpan<P>];
      const float dy = static_cast<float>(y) + 0.5f - p.y;
      for (int x = x0; x < x1; ++x, o += kSpan<P>) {
        const float dx = static_cast<float>(x) + 0.5f - p.x, lx = dx * cs + dy * sn, ly = dy * cs - dx * sn;
        size_t ink = 0;
        float k = 0.0f;
        if (picture) {
          const int cx = static_cast<int>(std::floor((lx / w + 1.0f) * 0.5f * static_cast<float>(g.art->width))), cy = static_cast<int>(std::floor((ly / h + 1.0f) * 0.5f * static_cast<float>(g.art->height)));
          if (cx < 0 || cy < 0 || cx >= g.art->width || cy >= g.art->height) continue;
          ink = (*frame)[static_cast<size_t>(cy) * static_cast<size_t>(g.art->width) + static_cast<size_t>(cx)];
          k = ink != 0 ? 1.0f : 0.0f;
        } else {
          k = Inside(g.shape, lx, ly, w, h);
          if (k > 0.0f && soft > 0.0f) {
            const float u = std::min(1.0f, std::sqrt(lx * lx / (w * w) + ly * ly / (h * h))), fall = Sat((1.0f - u) * least / soft);
            k *= fall * fall * (3.0f - 2.0f * fall);
          }
          if (k > 0.0f && g.hollow > 0.0f) {
            // 里面越靠边越浓，左上有一点高光
            const float in = Inside(g.shape, lx, ly, std::max(0.1f, w - wall), std::max(0.1f, h - wall)), u = (lx * lx + ly * ly) / (least * least);
            const float gx = dx + least * 0.38f, gy = dy + least * 0.38f, glint = Sat(0.5f - (std::sqrt(gx * gx + gy * gy) - least * 0.16f));
            k *= 1.0f - g.hollow * in * std::max(0.0f, 1.0f - 0.35f * u * u - glint);
          }
        }
        if (hard_) k = k >= 0.5f ? 1.0f : 0.0f;
        k *= p.opacity;
        if (k <= 0.002f) continue;
        if (lights) AddBright(x, y, palette[ink], k * g.bloom * (front ? 1.0f : 1.0f - AlphaOf(o)));
        if (front) BlendOver(o, inks[ink], k, 0.5f);
        else BlendUnder(o, inks[ink], k, 0.5f);
      }
    }
  }
}

template void SceneRenderer::DrawParticles(const Scene&, const SceneParticles&, bool, std::vector<uint8_t>&);
template void SceneRenderer::DrawParticles(const Scene&, const SceneParticles&, bool, std::vector<float>&);

}  // namespace suzu::render
