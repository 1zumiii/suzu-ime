#include "suzu/render/scene_parts.h"

#include <algorithm>
#include <cmath>

#include "mesh_tracer.h"
#include "scene_internal.h"
#include "suzu/render/display_list.h"
#include "suzu/render/scene_particles.h"
#include "suzu/render/scene_states.h"

namespace suzu::render {
namespace {

float Lerp(float a, float b, float k) noexcept { return a + (b - a) * k; }
LinearColor Blend(const LinearColor& a, const LinearColor& b, float k) noexcept {
  return LinearColor{std::max(0.0f, Lerp(a.r, b.r, k)), std::max(0.0f, Lerp(a.g, b.g, k)), std::max(0.0f, Lerp(a.b, b.b, k))};
}

// 换选、翻页：升到 1 再落回 0。出现：从 1 落到 0，等待时保持 1
float Envelope(const SceneAction& a, SceneEvent e, float t) noexcept {
  t -= a.delay;
  const float fall = std::max(0.01f, a.fall);
  if (e == SceneEvent::kAppear) return t <= 0.0f ? 1.0f : 1.0f - Ease(a.feel, t / fall);
  if (t <= 0.0f) return 0.0f;
  if (t < a.rise) return Ease(SceneSelectFeel::kSmooth, t / std::max(0.01f, a.rise));
  return 1.0f - Ease(a.feel, (t - a.rise) / fall);
}

template <class Fn>
float Most(const ScenePartProps& p, float start, Fn&& of) noexcept {
  float most = p.has_selected ? std::max(start, of(p.selected)) : start;
  for (const SceneAction& a : p.actions) most = a.on ? std::max(most, of(a.pose)) : most;
  for (const ScenePartState& s : p.states) most = std::max(most, of(s.pose));
  return most;
}

}  // namespace

ScenePose BlendPose(const ScenePose& p, float k) noexcept {
  const LinearColor white{1.0f, 1.0f, 1.0f}, dark{0.0f, 0.0f, 0.0f};
  ScenePose o;
  o.dx = p.dx * k, o.dy = p.dy * k;
  o.turn = Vec3{p.turn.x * k, p.turn.y * k, p.turn.z * k};
  o.scale = std::max(0.0f, Lerp(1.0f, p.scale, k));
  const auto squash = [&](float v) { return std::max(0.02f, Lerp(1.0f, v, k)); };
  o.squash = Vec3{squash(p.squash.x), squash(p.squash.y), squash(p.squash.z)};
  o.bend_x = p.bend_x * k, o.bend_z = p.bend_z * k;
  o.bright = std::max(0.0f, Lerp(1.0f, p.bright, k));
  o.opacity = Sat(Lerp(1.0f, p.opacity, k));
  o.tint = Blend(white, p.tint, k);
  o.glow = Blend(dark, p.glow, k);
  return o;
}

ScenePose MixPose(const ScenePose& a, const ScenePose& b, float k) noexcept {
  const auto at_least = [&](float x, float y, float lo) { return std::max(lo, Lerp(x, y, k)); };
  ScenePose o;
  o.dx = Lerp(a.dx, b.dx, k), o.dy = Lerp(a.dy, b.dy, k);
  o.turn = Vec3{Lerp(a.turn.x, b.turn.x, k), Lerp(a.turn.y, b.turn.y, k), Lerp(a.turn.z, b.turn.z, k)};
  o.scale = at_least(a.scale, b.scale, 0.0f);
  o.squash = Vec3{at_least(a.squash.x, b.squash.x, 0.02f), at_least(a.squash.y, b.squash.y, 0.02f), at_least(a.squash.z, b.squash.z, 0.02f)};
  o.bend_x = Lerp(a.bend_x, b.bend_x, k), o.bend_z = Lerp(a.bend_z, b.bend_z, k);
  o.bright = at_least(a.bright, b.bright, 0.0f), o.opacity = Sat(Lerp(a.opacity, b.opacity, k));
  o.tint = Blend(a.tint, b.tint, k), o.glow = Blend(a.glow, b.glow, k);
  return o;
}

ScenePose Compose(const ScenePose& a, const ScenePose& b) noexcept {
  ScenePose o;
  o.dx = a.dx + b.dx, o.dy = a.dy + b.dy;
  o.turn = Vec3{a.turn.x + b.turn.x, a.turn.y + b.turn.y, a.turn.z + b.turn.z};
  o.squash = Vec3{a.squash.x * b.squash.x, a.squash.y * b.squash.y, a.squash.z * b.squash.z};
  o.bend_x = a.bend_x + b.bend_x, o.bend_z = a.bend_z + b.bend_z;
  o.scale = a.scale * b.scale, o.bright = a.bright * b.bright, o.opacity = a.opacity * b.opacity;
  o.tint = LinearColor{a.tint.r * b.tint.r, a.tint.g * b.tint.g, a.tint.b * b.tint.b};
  o.glow = LinearColor{a.glow.r + b.glow.r, a.glow.g + b.glow.g, a.glow.b + b.glow.b};
  return o;
}

bool ScenePartProps::Reacts() const noexcept {
  return has_selected || !states.empty() || follow > 0.0f || std::any_of(actions.begin(), actions.end(), [](const SceneAction& a) { return a.on; });
}
float ScenePartProps::Tail() const noexcept {
  float most = std::max(has_selected ? ease : 0.0f, follow);
  for (const ScenePartState& s : states) most = std::max({most, s.ease, 0.06f});
  for (const SceneAction& a : actions) {
    if (a.on) most = std::max(most, a.delay + a.stagger * 9.0f + a.rise + a.fall);
  }
  return most;
}
float ScenePartProps::ReachX() const noexcept { return Most(*this, 0.0f, [](const ScenePose& p) { return std::fabs(p.dx) * 1.2f; }); }
float ScenePartProps::ReachY() const noexcept { return Most(*this, 0.0f, [](const ScenePose& p) { return std::fabs(p.dy) * 1.2f; }); }
float ScenePartProps::Grow() const noexcept { return Most(*this, 1.0f, [](const ScenePose& p) { return 1.0f + (p.scale * std::max({p.squash.x, p.squash.y, p.squash.z}) - 1.0f) * 1.2f; }); }
bool ScenePartProps::Bends() const noexcept { return Most(*this, 0.0f, [](const ScenePose& p) { return std::fabs(p.bend_x) + std::fabs(p.bend_z); }) > 0.0f; }

bool ScenePartProps::StatesMove(int frames, float fps) const noexcept {
  return std::any_of(moves.begin(), moves.end(), [](const SceneStateMove& m) { return m.cue == SceneCue::kAfter; }) ||
         std::any_of(states.begin(), states.end(), [&](const ScenePartState& s) { return (s.frames.empty() ? static_cast<size_t>(frames) : s.frames.size()) > 1 && (s.fps >= 0.0f ? s.fps : fps) > 0.0f; });
}

void SceneReactions::Reset() noexcept {
  auto states = std::move(states_);
  *this = SceneReactions{};
  if (states != nullptr) states->Clear(), states_ = std::move(states);
}

void SceneReactions::Hold(int kind, int source, int state) {
  if (states_ == nullptr) states_ = std::make_shared<SceneStates>();
  states_->hold = SceneStates::Hold{kind, source, state};
}

void SceneReactions::Suspend(double at) noexcept {
  if (!ready_) return;
  auto states = std::move(states_);
  auto sparks = std::move(sparks_);
  const double now = std::max(now_, at);  // 静止的画面早就不画了，最后一帧可能是很久以前
  const uint64_t theme = theme_;
  *this = SceneReactions{};
  if (sparks != nullptr) sparks->Rest();
  states_ = std::move(states), sparks_ = std::move(sparks), now_ = now, theme_ = theme, left_ = true;
}

bool SceneReactions::Step(const DisplayList& list, double now, float speed, float tail, bool reduced, const SceneTheme* states, uint64_t theme) {
  constexpr double kLong = 1e9;
  const int selected = list.selected;
  uint64_t content = 14695981039346656037ull;
  for (const char c : list.text_pool) content = (content ^ static_cast<uint8_t>(c)) * 1099511628211ull;
  const bool still = reduced || !(speed > 0.0f), fresh = !ready_ || now < now_;
  // 收起不久又弹出：当作接着打字，不重新演“出现”
  const bool resumed = !ready_ && left_ && theme == theme_ && now >= now_ && now - now_ <= kSceneKeep;
  speed_ = speed, left_ = false, theme_ = theme;
  SceneBeat beat;
  beat.now = now, beat.speed = speed, beat.still = still, beat.fresh = fresh && !resumed, beat.resumed = resumed, beat.asked = asked_;
  beat.selected = selected, beat.was = selected_, beat.count = list.cells.size();
  auto fire = [&](SceneEvent e, float way) {
    if (still) return;
    at_[static_cast<size_t>(e)] = now, way_[static_cast<size_t>(e)] = way;
    changed_ = now;
  };
  const RectF rect = selected >= 0 ? list.cells[static_cast<size_t>(selected)] : RectF{};
  if (fresh || content != content_ || list.cells.size() != count_) {
    // 换了一批候选：选中的程度直接到位，跟随的部件照样走过去
    cells_.assign(list.cells.size(), Cell{});
    if (selected >= 0) cells_[static_cast<size_t>(selected)] = Cell{-kLong, -kLong, true};
    if (resumed) at_.fill(-kLong), beat.typed = true;
    else if (fresh) at_.fill(-kLong), fire(SceneEvent::kAppear, 1.0f);
    else if (list.page != page_) fire(SceneEvent::kPage, list.page > page_ ? 1.0f : -1.0f), beat.paged = true;
    else beat.typed = true;
  } else if (selected != selected_) {
    if (selected_ >= 0) cells_[static_cast<size_t>(selected_)].selected = false, cells_[static_cast<size_t>(selected_)].off = still ? -kLong : now;
    if (selected >= 0) cells_[static_cast<size_t>(selected)].selected = true, cells_[static_cast<size_t>(selected)].on = still ? -kLong : now;
    fire(SceneEvent::kSelect, selected > selected_ ? 1.0f : -1.0f), beat.moved = true;
  }
  cues_ = (beat.fresh ? 1u : 0u) | (beat.moved ? 2u : 0u) | (beat.paged ? 4u : 0u) | (beat.typed ? 8u : 0u) | (asked_ >= 0 ? 1u << asked_ : 0u);
  fresh_ = fresh, still_ = still;
  if (asked_ >= 0 && asked_ < static_cast<int>(kSceneEvents)) fire(static_cast<SceneEvent>(asked_), 1.0f);
  asked_ = -1;
  if (states != nullptr) {
    if (states_ == nullptr) states_ = std::make_shared<SceneStates>();
    if (states_->Step(*states, beat)) changed_ = now;
  }
  if (selected >= 0) {
    const auto same = [&](const RectF& r) { return std::fabs(r.left - rect.left) + std::fabs(r.right - rect.right) + std::fabs(r.top - rect.top) < 1.0f; };
    if (stops_.empty() || fresh || still) stops_.assign(1, Stop{-kLong, rect});
    else if (!same(stops_.back().rect)) stops_.push_back(Stop{now, rect}), changed_ = now;
    if (stops_.size() > 8) stops_.erase(stops_.begin());
  }
  selected_ = selected, content_ = content, count_ = list.cells.size(), page_ = list.page, now_ = now, ready_ = true;
  return !still && (now - changed_) * speed < static_cast<double>(tail);
}

float SceneReactions::Level(int cell, float ease) const noexcept {
  if (cell < 0 || static_cast<size_t>(cell) >= cells_.size()) return 0.0f;
  const Cell& c = cells_[static_cast<size_t>(cell)];
  const double span = std::max(0.001, static_cast<double>(ease) / std::max(0.01f, speed_));
  const auto up = [&](double t) { return std::clamp((t - c.on) / span, 0.0, 1.0); };
  const float k = static_cast<float>(c.selected ? up(now_) : std::max(0.0, up(c.off) - (now_ - c.off) / span));
  return k * k * (3.0f - 2.0f * k);
}

ScenePose SceneReactions::Acting(const ScenePartProps& p, int cell) const noexcept {
  ScenePose sum;
  for (size_t i = 0; i < kSceneEvents; ++i) {
    const SceneAction& a = p.actions[i];
    const SceneEvent e = static_cast<SceneEvent>(i);
    if (!a.on || at_[i] < -1e8) continue;
    if (e == SceneEvent::kSelect && cell >= 0 && cell != selected_) continue;  // 挂在每个候选上时只有选中的那格动
    float t = static_cast<float>(std::min(1e4, now_ - at_[i])) * speed_;
    if (cell > 0 && e != SceneEvent::kSelect) t -= a.stagger * static_cast<float>(cell);
    const float k = Envelope(a, e, t);
    if (k == 0.0f) continue;
    ScenePose q = BlendPose(a.pose, k);
    if (a.directional && way_[i] < 0.0f) q.dx = -q.dx, q.turn = Vec3{q.turn.x, -q.turn.y, -q.turn.z}, q.bend_z = -q.bend_z;
    sum = Compose(sum, q);
  }
  return sum;
}

RectF SceneReactions::Followed(float seconds, SceneSelectFeel feel) const noexcept {
  if (stops_.empty()) return {};
  RectF at = stops_.front().rect;
  for (size_t i = 1; i < stops_.size(); ++i) {
    const double until = i + 1 < stops_.size() ? stops_[i + 1].at : now_;
    const float k = Ease(feel, static_cast<float>((until - stops_[i].at) * speed_ / std::max(0.01f, seconds)));
    const RectF& to = stops_[i].rect;
    at = RectF{Lerp(at.left, to.left, k), Lerp(at.top, to.top, k), Lerp(at.right, to.right, k), Lerp(at.bottom, to.bottom, k)};
  }
  return at;
}

void AlongRoute(const SceneRoute& r, const RectF& rect, float s, double t, float& x, float& y, bool& back) noexcept {
  using A = SceneRoute::Along;
  double u = r.period_s > 0.0f ? std::fmod(t / r.period_s + r.start, 1.0) : r.start;
  back = false;
  if (r.back && r.along != A::kAround && r.period_s > 0.0f) back = u > 0.5, u = back ? 2.0 - 2.0 * u : 2.0 * u;
  const float in = r.inset * s, k = static_cast<float>(u);
  const float l = rect.left + in, rr = std::max(l, rect.right - in), tp = rect.top + in, b = std::max(tp, rect.bottom - in);
  switch (r.along) {
    case A::kTop: x = Lerp(l, rr, k), y = rect.top; break;
    case A::kBottom: x = Lerp(l, rr, k), y = rect.bottom; break;
    case A::kLeft: x = rect.left, y = Lerp(tp, b, k); break;
    case A::kRight: x = rect.right, y = Lerp(tp, b, k); break;
    case A::kAround: {
      const float w = rect.Width(), h = rect.Height();
      float d = k * 2.0f * (w + h);
      back = d >= w + h;
      if (d < w) x = rect.left + d, y = rect.top;
      else if ((d -= w) < h) x = rect.right, y = rect.top + d;
      else if ((d -= h) < w) x = rect.right - d, y = rect.bottom;
      else x = rect.left, y = rect.bottom - (d - w);
      break;
    }
    case A::kNone: break;
  }
}

void MeshHalf(const Mesh& mesh, float& half_w, float& half_h) noexcept {
  half_w = half_h = 0.0f;
  for (const Vec3& v : mesh.positions) half_w = std::max(half_w, std::fabs(v.x)), half_h = std::max(half_h, std::fabs(v.y));
}

namespace {

// 一个方向上的换算：两头平移，中段拉长
struct Axis {
  bool on = false;
  float a = 0.0f, b = 0.0f;       // 原来中段的起止
  float grow = 0.0f, k = 1.0f;    // 两头各挪多少；目标太小时整个缩的倍数
  float mid = 1.0f;               // 中段的倍数

  Axis(bool use, float half, float target, const std::array<float, 2>& cut) : on(use && half > 1e-6f && target > 0.0f) {
    if (!on) return;
    a = (cut[0] * 2.0f - 1.0f) * half, b = (cut[1] * 2.0f - 1.0f) * half;
    const float ends = 2.0f * half - (b - a);
    if (2.0f * target < ends) k = 2.0f * target / ends;
    grow = std::max(target - half, -(b - a) * 0.5f);
    mid = b - a > 1e-6f ? (b - a + 2.0f * grow) / (b - a) : 1.0f;
  }
  float At(float v) const noexcept {
    if (!on) return v;
    const float c = (a + b) * 0.5f;
    return (v <= a ? v - grow : v >= b ? v + grow : c + (v - c) * mid) * k;
  }
  bool Inside(float v) const noexcept { return on && v > a && v < b; }
};

// 沿着一个三角形的面走，贴图坐标往哪边变、变多快
struct Slope { Vec3 u{}, v{}; };
Slope SlopeOf(const Mesh& mesh, const uint32_t* id) noexcept {
  const Vec3 e1 = mesh.positions[id[1]] - mesh.positions[id[0]], e2 = mesh.positions[id[2]] - mesh.positions[id[0]];
  const float a = Dot(e1, e1), b = Dot(e1, e2), c = Dot(e2, e2), det = a * c - b * b;
  if (!(det > 1e-14f)) return Slope{};
  const Vec3 p = (e1 * c - e2 * b) * (1.0f / det), q = (e2 * a - e1 * b) * (1.0f / det);
  const TexCoord &t = mesh.coords[id[0]], &t1 = mesh.coords[id[1]], &t2 = mesh.coords[id[2]];
  return Slope{p * (t1.u - t.u) + q * (t2.u - t.u), p * (t1.v - t.v) + q * (t2.v - t.v)};
}

}  // namespace

std::shared_ptr<const Mesh> StretchMesh(const Mesh& mesh, const SceneStretch& how, float half_w, float half_h, bool lay) {
  float w = 0.0f, h = 0.0f;
  MeshHalf(mesh, w, h);
  const Axis x(how.x, w, half_w, how.cut_x), y(how.y, h, half_h, how.cut_y);
  auto out = std::make_shared<Mesh>();
  out->parts = mesh.parts, out->texels = mesh.texels;
  const bool mapped = !mesh.coords.empty();
  out->surface = mesh.surface * std::max(1.0f, half_w / std::max(1e-3f, w)) * std::max(1.0f, half_h / std::max(1e-3f, h));
  // 只横着重复：整个落在中段里的三角形照原样多排几份，其余的照常拉长
  const float span = x.b - x.a, room = span * x.mid;
  const int copies = how.repeat && x.on && span > 1e-4f && x.k >= 1.0f ? std::clamp(static_cast<int>(std::lround(room / span)), 0, 64) : -1;
  const float eps = span * 0.001f;
  auto within = [&](float v) { return v >= x.a - eps && v <= x.b + eps; };
  for (Mesh::Part& part : out->parts) {
    const uint32_t first = part.first_index, count = part.index_count;
    part.first_index = static_cast<uint32_t>(out->indices.size());
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
      const uint32_t id[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
      const bool tiled = copies >= 0 && within(mesh.positions[id[0]].x) && within(mesh.positions[id[1]].x) && within(mesh.positions[id[2]].x);
      const int n = tiled ? copies : 1;
      const Slope slope = mapped && lay ? SlopeOf(mesh, id) : Slope{};
      for (int c = 0; c < n; ++c) {
        const float step = tiled ? room / static_cast<float>(copies) : 0.0f;
        for (const uint32_t v : id) {
          const Vec3 p = mesh.positions[v];
          const float px = tiled ? x.a - x.grow + (p.x - x.a) * step / span + step * static_cast<float>(c) : x.At(p.x);
          out->indices.push_back(static_cast<uint32_t>(out->positions.size()));
          out->positions.push_back(Vec3{px, y.At(p.y), p.z});
          if (mapped) {  // 顶点挪了多远，贴图就接着铺多远
            const Vec3 moved = out->positions.back() - p;
            const TexCoord& t = mesh.coords[v];
            out->coords.push_back(TexCoord{t.u + Dot(slope.u, moved), t.v + Dot(slope.v, moved)});
          }
          if (mesh.normals.empty()) continue;
          Vec3 q = mesh.normals[v];
          if (!tiled && x.Inside(p.x)) q.x /= std::max(0.05f, x.mid);
          if (y.Inside(p.y)) q.y /= std::max(0.05f, y.mid);
          out->normals.push_back(q);
        }
      }
    }
    part.index_count = static_cast<uint32_t>(out->indices.size()) - part.first_index;
  }
  // 照原样拉长时三角形一个不多，沿用同一棵树
  if (mesh.tracer != nullptr) out->tracer = copies >= 0 ? MeshTracer::Build(*out) : mesh.tracer->Moved(*out);
  return out;
}

}  // namespace suzu::render
