#include "suzu/render/scene_states.h"

#include <algorithm>
#include <cmath>

#include "scene_internal.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {
namespace {

constexpr int kSteps = 8;        // 一帧里最多连着换几次，写成死循环时不会卡住
constexpr int kCatchUp = 1024;   // 补上收起的那段时间时，最多连着换几次
constexpr double kPause = 0.5;   // 两帧隔这么久，当作停画过
constexpr std::array<SceneCue, 3> kTouches{SceneCue::kType, SceneCue::kSelect, SceneCue::kPage};
constexpr double kLongAgo = 1000.0;

int Count(const ScenePartState& s, int frames) noexcept { return s.frames.empty() ? std::max(1, frames) : static_cast<int>(s.frames.size()); }
float Rate(const ScenePartState& s, float fps) noexcept { return s.fps >= 0.0f ? s.fps : fps; }
int Shown(const ScenePartState& s, int frames, float fps, double t) noexcept {
  const int n = Count(s, frames);
  const double k = std::floor(std::max(0.0, t) * static_cast<double>(Rate(s, fps)));
  const int i = s.loop ? static_cast<int>(std::fmod(k, static_cast<double>(n))) : static_cast<int>(std::min(k, static_cast<double>(n - 1)));
  return s.frames.empty() ? i : s.frames[static_cast<size_t>(i)];
}
bool From(const SceneStateMove& r, int state) noexcept { return r.from < 0 || r.from == state; }

// 在这个状态里发生这件事，会不会换到别的状态
bool Leaves(const ScenePartProps& p, int state, SceneCue cue) noexcept {
  const auto r = std::find_if(p.moves.begin(), p.moves.end(), [&](const SceneStateMove& a) { return a.cue == cue && From(a, state); });
  return r != p.moves.end() && r->to != state;
}

}  // namespace

// “过几秒”从什么时候算起。要去的状态会被打字等操作打断，而现在的状态不理会时，每次操作都重新计时：一直打字就不会睡着
double SceneStates::Since(const Part& p, const Machine& m, const SceneStateMove& r) const noexcept {
  double at = m.wait;
  for (size_t i = 0; i < kTouches.size(); ++i) {
    if (m.touched[i] > at && Leaves(*p.props, r.to, kTouches[i]) && !Leaves(*p.props, m.state, kTouches[i])) at = m.touched[i];
  }
  return at;
}

double SceneStates::Length(const Part& p, const ScenePartState& s) const noexcept {
  const int n = Count(s, p.frames);
  const float fps = Rate(s, p.fps);
  if (n > 1 && fps > 0.0f) return static_cast<double>(n) / static_cast<double>(fps);
  return std::max(0.05, static_cast<double>(s.ease) / static_cast<double>(std::max(0.01f, speed_)));
}

ScenePose SceneStates::Now(const ScenePartState& to, const Machine& m, double now) const noexcept {
  const float t = static_cast<float>(std::min(kLongAgo, now - m.since)) * std::max(0.01f, speed_);
  return t >= to.ease ? to.pose : MixPose(m.from, to.pose, Ease(to.feel, std::max(0.0f, t) / std::max(0.001f, to.ease)));
}

void SceneStates::Enter(const Part& p, Machine& m, int to, double at, bool instant) noexcept {
  const std::vector<ScenePartState>& all = p.props->states;
  m.from = instant ? all[static_cast<size_t>(to)].pose : Now(all[static_cast<size_t>(m.state)], m, at);
  m.state = to, m.since = instant ? at - kLongAgo : at, m.wait = at;
}

// 从上往下找第一条对得上的
bool SceneStates::Fire(const Part& p, Machine& m, SceneCue cue, bool instant) noexcept {
  for (const SceneStateMove& r : p.props->moves) {
    if (r.cue != cue || !From(r, m.state)) continue;
    Enter(p, m, r.to, now_, instant);
    if (instant) Settle(p, m);
    return true;
  }
  return false;
}

// 直接到位时，放完就走的状态一路走到停得住的那个
void SceneStates::Settle(const Part& p, Machine& m) noexcept {
  for (int i = 0; i < kSteps; ++i) {
    const auto& all = p.props->moves;
    const auto r = std::find_if(all.begin(), all.end(), [&](const SceneStateMove& a) { return a.cue == SceneCue::kEnd && From(a, m.state) && a.to != m.state; });
    if (r == all.end()) return;
    Enter(p, m, r->to, now_, true);
  }
}

bool SceneStates::Run(const Part& p, Machine& m, bool paused, int steps) noexcept {
  bool any = false;
  for (int i = 0; i < steps; ++i) {
    const SceneStateMove* next = nullptr;
    double due = 0.0;
    for (const SceneStateMove& r : p.props->moves) {
      if (!From(r, m.state) || (r.cue != SceneCue::kEnd && r.cue != SceneCue::kAfter)) continue;
      if (r.from < 0 && r.to == m.state) continue;  // “任意状态”不会自己接自己
      if (r.cue == SceneCue::kAfter && paused) continue;
      const double at = r.cue == SceneCue::kAfter ? Since(p, m, r) + static_cast<double>(r.after) : m.since + Length(p, p.props->states[static_cast<size_t>(m.state)]);
      if (at <= now_ && (next == nullptr || at < due)) next = &r, due = at;
    }
    if (next == nullptr) break;
    Enter(p, m, next->to, std::max(due, m.since), false);
    any = true;
  }
  return any;
}

bool SceneStates::Step(const SceneTheme& theme, const SceneBeat& b) {
  const bool fresh = b.fresh || theme_ != theme.serial || all_.empty();
  const bool paused = !b.resumed && b.now - now_ > kPause;
  const double left = now_;
  now_ = b.now, speed_ = b.speed;
  if (fresh) all_.clear();
  theme_ = theme.serial;
  size_t at = 0;
  bool any = false;
  const auto step = [&](int kind, const auto& m, int frames, float fps) {
    if (m.props.states.empty()) return;
    if (at >= all_.size()) all_.emplace_back();
    Part& p = all_[at++];
    // 主题的部件表可能已经搬了地方，每一步重新指过去
    p.props = &m.props, p.frames = frames, p.fps = fps, p.each = m.anchor == SceneAnchor::kItem;
    p.held = hold.state >= 0 && hold.kind == kind && hold.source == m.source ? std::min(hold.state, static_cast<int>(m.props.states.size()) - 1) : -1;
    const Machine start{0, b.now, b.now, m.props.states.front().pose, {-1e9, -1e9, -1e9}};
    const bool typed = b.typed || b.paged;
    if (p.each && (typed || p.cells.size() != b.count || p.cells.empty())) {
      // 换了一批候选：各格从头来过，已经选中的那格直接到位
      p.cells.assign(b.count, start);
      if (b.selected >= 0 && static_cast<size_t>(b.selected) < b.count) Fire(p, p.cells[static_cast<size_t>(b.selected)], SceneCue::kSelect, true);
    } else if (p.cells.empty()) {
      p.cells.assign(1, start);
    }
    // 候选窗是上屏或取消才收起的，收起也算一次操作
    if (b.resumed) for (Machine& c : p.cells) c.touched[0] = std::max(c.touched[0], left);
    for (Machine& c : p.cells) {
      if (b.still) c.wait = b.now;
      else any = Run(p, c, paused, b.resumed ? kCatchUp : kSteps) || any;
      if (paused) c.wait = b.now;
    }
    // 减少动态效果时停在起始状态，只有每个候选的选中与否照样换
    const std::array<bool, 3> touched{b.typed, b.moved, b.paged};
    for (Machine& c : p.cells) for (size_t i = 0; i < touched.size(); ++i) if (touched[i]) c.touched[i] = b.now;
    const auto all = [&](SceneCue cue) { if (!b.still) for (Machine& c : p.cells) any = Fire(p, c, cue, false) || any; };
    if (b.fresh || b.asked == 0) all(SceneCue::kAppear);
    if (b.typed || b.asked == 3) all(SceneCue::kType);
    if (b.paged || b.asked == 2) all(SceneCue::kPage);
    if (b.moved || b.asked == 1) {
      if (!p.each) all(SceneCue::kSelect);
      const auto one = [&](int i, SceneCue cue) { if (p.each && i >= 0 && static_cast<size_t>(i) < p.cells.size()) any = Fire(p, p.cells[static_cast<size_t>(i)], cue, b.still) || any; };
      if (b.moved) one(b.was, SceneCue::kLeave);
      one(b.selected, SceneCue::kSelect);
    }
  };
  for (const SceneThemeModel& m : theme.models) step(0, m, 1, 0.0f);
  for (const SceneThemeSprite& m : theme.sprites) step(1, m, static_cast<int>(m.art->frames.size()), m.fps);
  for (const SceneThemeHalo& m : theme.halos) step(2, m, 1, 0.0f);
  for (const SceneThemeRing& m : theme.rings) step(3, m, 1, 0.0f);
  for (const SceneThemeLight& m : theme.lights) step(4, m, 1, 0.0f);
  return any && !b.still;
}

int SceneStates::At(const ScenePartProps& p, int cell) const noexcept {
  if (p.machine < 0 || static_cast<size_t>(p.machine) >= all_.size()) return 0;
  const Part& own = all_[static_cast<size_t>(p.machine)];
  if (own.held >= 0) return own.held;
  const size_t i = own.each ? static_cast<size_t>(std::max(0, cell)) : 0;
  return i < own.cells.size() ? own.cells[i].state : 0;
}

SceneStates::Look SceneStates::See(const ScenePartProps& p, int cell, int frames, float fps, double t) const noexcept {
  if (p.machine < 0 || static_cast<size_t>(p.machine) >= all_.size()) return Rest(p, frames, fps, t);
  const Part& own = all_[static_cast<size_t>(p.machine)];
  if (own.held >= 0) {
    const ScenePartState& s = p.states[static_cast<size_t>(own.held)];
    return Look{s.pose, Shown(s, frames, fps, s.loop ? t : std::fmod(t, Length(own, s) + 0.6))};
  }
  const size_t i = own.each ? static_cast<size_t>(std::max(0, cell)) : 0;
  if (i >= own.cells.size()) return Rest(p, frames, fps, t);
  const Machine& m = own.cells[i];
  const ScenePartState& s = p.states[static_cast<size_t>(m.state)];
  return Look{Now(s, m, now_), Shown(s, frames, fps, now_ - m.since)};
}

SceneStates::Look SceneStates::Rest(const ScenePartProps& p, int frames, float fps, double t) noexcept {
  return Look{p.states.front().pose, Shown(p.states.front(), frames, fps, t)};
}

}  // namespace suzu::render
