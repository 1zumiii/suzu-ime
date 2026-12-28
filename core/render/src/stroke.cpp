#include "suzu/render/stroke.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {
namespace {

constexpr float kQuarter = 1.5707963f;
constexpr float kTan22 = 0.41421356f;  // 切角向内平移时端点沿边移动的比例

// 沿轮廓顺时针走，起点在左上角的正中。每条边连同两头各半个角算一段
class Outline {
 public:
  Outline(const RectF& rect, const Corners& corners, bool chamfer) : chamfer_(chamfer) {
    const float w = rect.Width(), h = rect.Height();
    for (size_t i = 0; i < 4; ++i) {
      r_[i] = std::clamp(corners[i], 0.0f, std::min(w, h) * 0.5f);
      arc_[i] = r_[i] * (chamfer ? 1.41421356f : kQuarter);
    }
    origin_ = {StrokePoint{rect.left, rect.top}, StrokePoint{rect.right, rect.top},
               StrokePoint{rect.right, rect.bottom}, StrokePoint{rect.left, rect.bottom}};
    for (int i = 0; i < 4; ++i) {
      side_[i] = i % 2 == 0 ? w : h;
      const size_t a = static_cast<size_t>(i), b = (a + 1) % 4;
      start_[i + 1] = start_[i] + side_[i] - (r_[a] + r_[b]) + (arc_[a] + arc_[b]) * 0.5f;
    }
  }

  float Total() const noexcept { return start_[4]; }
  float Start(int side) const noexcept { return start_[side]; }
  float Length(int side) const noexcept { return start_[side + 1] - start_[side]; }
  float Arc(int corner) const noexcept { return arc_[static_cast<size_t>(corner)]; }

  // 一段连续描边的范围；ring 为首尾相接的一整圈
  void SetRun(float from, float to, bool ring) noexcept { from_ = from, to_ = to, ring_ = ring; }

  // 轮廓上 s 处向内 depth 的点
  StrokePoint At(float s, float depth) const noexcept {
    const float total = Total();
    // 直角处两条边的方向不连续，两头要落在自己这条边上
    if (!ring_) s = std::clamp(s, from_ + 2e-3f, std::max(from_ + 2e-3f, to_ - 2e-3f));
    const float lap = std::floor(s / total) * total;
    float t = s - lap;
    int i = 0;
    while (i < 3 && t >= start_[i + 1]) ++i;
    t -= start_[i];
    const int next = (i + 1) % 4;
    const float r0 = r_[static_cast<size_t>(i)], r1 = r_[static_cast<size_t>(next)], half = Arc(i) * 0.5f, straight = side_[i] - (r0 + r1);
    if (t < half) return Corner(i, 0.5f + t / Arc(i), depth);
    if (t > half + straight) return Corner(next, (t - half - straight) / Arc(next), depth);
    // 拐过角的描边在内侧留出角的位置，免得两条边叠在一起；到角为止的不用留
    const float begin = lap + start_[i], end = lap + start_[i + 1];
    float x = r0 + t - half;
    if (ring_ || from_ < begin + half - 1e-3f) x = std::max(x, Reach(i, depth));
    if (ring_ || to_ > end - Arc(next) * 0.5f + 1e-3f) x = std::min(x, side_[i] - Reach(next, depth));
    const StrokePoint d = Direction(i), n = Direction(i + 1), o = origin_[static_cast<size_t>(i)];
    return StrokePoint{o.x + d.x * x + n.x * depth, o.y + d.y * x + n.y * depth};
  }

 private:
  static StrokePoint Direction(int side) noexcept {
    constexpr StrokePoint d[4] = {{1.0f, 0.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}};
    return d[side % 4];
  }
  // 向内 depth 时，直边从离顶点多远处开始
  float Reach(int corner, float depth) const noexcept {
    const float r = r_[static_cast<size_t>(corner)];
    return std::max(depth, chamfer_ ? r + depth * kTan22 : r);
  }
  // u 从 0 到 1 由上一条边转到这条边
  StrokePoint Corner(int i, float u, float depth) const noexcept {
    const float m = Reach(i, depth);
    float a = 0.0f, b = 0.0f;  // 到上一条边、到这条边的距离
    if (chamfer_) {
      a = depth + (m - depth) * u, b = m + (depth - m) * u;
    } else {
      const float inner = m - depth;
      a = m - inner * std::cos(u * kQuarter), b = m - inner * std::sin(u * kQuarter);
    }
    const StrokePoint d = Direction(i), n = Direction(i + 1), o = origin_[static_cast<size_t>(i)];
    return StrokePoint{o.x + d.x * a + n.x * b, o.y + d.y * a + n.y * b};
  }

  bool chamfer_ = false, ring_ = false;
  Corners r_{}, arc_{};
  float from_ = 0.0f, to_ = 0.0f;
  std::array<StrokePoint, 4> origin_{};
  std::array<float, 4> side_{};
  std::array<float, 5> start_{};
};

struct Segment {
  float from = 0.0f, to = 0.0f, width = 0.0f;
};

// 相邻两段粗细不同时，在交界处平滑过渡
float Blend(const Segment& a, const Segment& b) noexcept {
  return std::min({std::fabs(a.width - b.width), (a.to - a.from) * 0.5f, (b.to - b.from) * 0.5f});
}

float WidthAt(const std::vector<Segment>& run, float s, bool ring) noexcept {
  const size_t n = run.size();
  size_t i = 0;
  while (i + 1 < n && s >= run[i].to) ++i;
  auto mix = [](const Segment& a, const Segment& b, float at) {
    const float h = Blend(a, b);
    if (h <= 0.0f || std::fabs(at) >= h) return at < 0.0f ? a.width : b.width;
    const float t = (at / h + 1.0f) * 0.5f;
    return a.width + (b.width - a.width) * t * t * (3.0f - 2.0f * t);
  };
  const Segment& here = run[i];
  if (s - here.from < here.to - s) {
    if (i > 0) return mix(run[i - 1], here, s - here.from);
    return ring && n > 1 ? mix(run[n - 1], here, s - here.from) : here.width;
  }
  if (i + 1 < n) return mix(here, run[i + 1], s - here.to);
  return ring && n > 1 ? mix(here, run[0], s - here.to) : here.width;
}

}  // namespace

bool SegmentedStroke::Visible() const noexcept {
  for (int i = 0; i < 4; ++i) {
    if (sides[static_cast<size_t>(i)] > 0.0f || corners[static_cast<size_t>(i)] > 0.0f) return true;
  }
  return false;
}

std::vector<StrokeLoop> BuildSegmentedStroke(const RectF& rect, const Corners& corners, bool chamfer, const SegmentedStroke& stroke) {
  std::vector<StrokeLoop> loops;
  if (rect.Empty() || !stroke.Visible()) return loops;
  Outline line(rect, corners, chamfer);
  const float thickest = std::min(rect.Width(), rect.Height()) * 0.5f;
  auto width = [&](float w) { return std::clamp(w, 0.0f, thickest); };

  // 从左上角起依次是角、边、角、边……；占满时没有长度的段略去
  std::vector<Segment> all;
  for (int i = 0; i < 4; ++i) {
    const size_t at = static_cast<size_t>(i), before = static_cast<size_t>((i + 3) % 4);
    const float lead = line.Length(static_cast<int>(before)) * (1.0f - std::clamp(stroke.spans[before], 0.0f, 1.0f)) * 0.5f;
    const float gap = line.Length(i) * (1.0f - std::clamp(stroke.spans[at], 0.0f, 1.0f)) * 0.5f;
    const float s0 = line.Start(i), s1 = s0 + line.Length(i);
    const Segment parts[2] = {{s0 - lead, s0 + gap, width(stroke.corners[at])}, {s0 + gap, s1 - gap, width(stroke.sides[at])}};
    for (const Segment& p : parts) {
      if (p.to - p.from > 1e-3f) all.push_back(p);
    }
  }
  if (all.empty()) return loops;

  // 分成几段连续的。从一个空段之后开始数，跨过起点的那段才不会被切开
  const auto blank = std::find_if(all.begin(), all.end(), [](const Segment& s) { return s.width <= 0.0f; });
  const bool ring = blank == all.end();
  if (!ring) {
    const auto rest = std::rotate(all.begin(), blank, all.end());
    for (auto s = rest; s != all.end(); ++s) s->from += line.Total(), s->to += line.Total();
  }

  for (size_t i = 0; i < all.size();) {
    if (all[i].width <= 0.0f) {
      ++i;
      continue;
    }
    std::vector<Segment> run;
    while (i < all.size() && all[i].width > 0.0f) run.push_back(all[i++]);
    const float from = run.front().from, to = run.back().to;
    line.SetRun(from, to, ring);

    const float head = !ring && stroke.round ? std::min(run.front().width, to - from) * 0.5f : 0.0f;
    const float tail = !ring && stroke.round ? std::min(run.back().width, to - from) * 0.5f : 0.0f;

    // 取样：两端、圆头、粗细过渡和每个角
    std::vector<float> at{from, to};
    auto add = [&](float s) {
      if (s > from && s < to) at.push_back(s);
    };
    for (int k = 1; k <= 10; ++k) {
      const float t = 1.0f - std::cos(kQuarter * k / 10.0f);
      if (head > 0.0f) add(from + head * t);
      if (tail > 0.0f) add(to - tail * t);
    }
    for (size_t k = 0; k < run.size(); ++k) {
      if (k + 1 == run.size() && !ring) break;
      const Segment &a = run[k], &b = run[(k + 1) % run.size()];
      const float h = Blend(a, b);
      for (int j = -4; j <= 4; ++j) {
        add(a.to + h * static_cast<float>(j) / 4.0f);
        if (ring && k + 1 == run.size()) add(from + h * static_cast<float>(j) / 4.0f);
      }
    }
    for (int lap = -1; lap <= 1; ++lap) {
      for (int k = 0; k < 4; ++k) {
        const float mid = line.Start(k) + line.Total() * static_cast<float>(lap), arc = line.Arc(k);
        const int steps = chamfer ? 2 : std::clamp(static_cast<int>(std::ceil(std::sqrt(std::max(0.0f, arc)) * 2.0f)) * 2, 4, 32);
        for (int j = 0; j <= steps; ++j) add(mid + arc * (static_cast<float>(j) / steps - 0.5f));
      }
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](float a, float b) { return b - a < 1e-4f; }), at.end());

    StrokeLoop outer, inner;
    for (const float s : at) {
      const float w = WidthAt(run, s, ring);
      float cut = 1.0f;  // 圆头处剩下的一半粗细
      if (head > 0.0f && s - from < head) cut = std::min(cut, std::sqrt(std::max(0.0f, 1.0f - std::pow(1.0f - (s - from) / head, 2.0f))));
      if (tail > 0.0f && to - s < tail) cut = std::min(cut, std::sqrt(std::max(0.0f, 1.0f - std::pow(1.0f - (to - s) / tail, 2.0f))));
      outer.push_back(line.At(s, w * 0.5f * (1.0f - cut)));
      inner.push_back(line.At(s, w * 0.5f * (1.0f + cut)));
    }
    if (ring) {
      std::reverse(inner.begin(), inner.end());
      loops.push_back(std::move(outer));
      loops.push_back(std::move(inner));
    } else {
      outer.insert(outer.end(), inner.rbegin(), inner.rend());
      loops.push_back(std::move(outer));
    }
  }
  return loops;
}

void RasterizeLoops(const std::vector<StrokeLoop>& loops, int x0, int y0, int width, int height, std::vector<float>& out) {
  out.assign(static_cast<size_t>(std::max(0, width)) * static_cast<size_t>(std::max(0, height)), 0.0f);
  if (width <= 0 || height <= 0) return;
  // 每行先记各像素的面积增量，再从左到右累加。左边界外的边并到第 0 列，右边界外的不影响左边
  std::vector<float> delta((static_cast<size_t>(width) + 2) * static_cast<size_t>(height), 0.0f);
  const float limit = static_cast<float>(width);
  auto edge = [&](StrokePoint p, StrokePoint q) {
    if (p.y == q.y) return;
    const float dir = p.y < q.y ? 1.0f : -1.0f;
    if (p.y > q.y) std::swap(p, q);
    const float slope = (q.x - p.x) / (q.y - p.y);
    const int top = std::max(0, static_cast<int>(std::floor(p.y))), bottom = std::min(height, static_cast<int>(std::ceil(q.y)));
    for (int y = top; y < bottom; ++y) {
      const float ya = std::max(p.y, static_cast<float>(y)), yb = std::min(q.y, static_cast<float>(y + 1)), dy = yb - ya;
      if (dy <= 0.0f) continue;
      float xa = std::clamp(p.x + (ya - p.y) * slope, 0.0f, limit), xb = std::clamp(p.x + (yb - p.y) * slope, 0.0f, limit);
      if (xa > xb) std::swap(xa, xb);
      float* row = &delta[static_cast<size_t>(y) * (static_cast<size_t>(width) + 2)];
      const int first = static_cast<int>(xa), last = std::max(first, static_cast<int>(std::ceil(xb)) - 1);
      const float d = dir * dy;
      if (first == last) {
        const float mid = (xa + xb) * 0.5f - static_cast<float>(first);
        row[first] += d * (1.0f - mid);
        row[first + 1] += d * mid;
        continue;
      }
      // 斜边跨过几列时，按每列里的面积分摊
      const float inv = 1.0f / (xb - xa);
      float covered = 0.0f;
      for (int x = first; x <= last; ++x) {
        const float l = std::max(xa, static_cast<float>(x)), r = std::min(xb, static_cast<float>(x + 1));
        const float share = (r - l) * inv, mid = (l + r) * 0.5f - static_cast<float>(x);
        row[x] += d * share * (1.0f - mid);
        row[x + 1] += d * share * mid;
        covered += share;
      }
      row[last + 1] += d * (1.0f - covered);
    }
  };
  const auto local = [&](const StrokePoint& p) { return StrokePoint{p.x - static_cast<float>(x0), p.y - static_cast<float>(y0)}; };
  for (const StrokeLoop& loop : loops) {
    for (size_t i = 0; i < loop.size(); ++i) edge(local(loop[i]), local(loop[(i + 1) % loop.size()]));
  }
  for (int y = 0; y < height; ++y) {
    const float* row = &delta[static_cast<size_t>(y) * (static_cast<size_t>(width) + 2)];
    float sum = 0.0f;
    for (int x = 0; x < width; ++x) {
      sum += row[x];
      out[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] = std::min(1.0f, std::fabs(sum));
    }
  }
}

}  // namespace suzu::render
