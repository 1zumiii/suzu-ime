// 逐帧绘制像素装置：几何只在候选变化时重搭，液面与光照每帧计算
#include <algorithm>
#include <cmath>

#include "pixel_place.h"

namespace suzu::render {
namespace {

constexpr float kPi = 3.14159265f;  // 各处起伏的周期都能整除 4 秒，录下来首尾相接
constexpr float kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
constexpr int kMaxGrid = 1200 * 700;  // 主题可能来自别人，格子再多就不画了

float Dither(int x, int y) noexcept { return kBayer[y & 3][x & 3] / 16.0f - 0.47f; }

float Power(float v, int n) noexcept {
  for (; n > 1; n >>= 1) v *= v;
  return v;
}

// 圆角处每一行比中间缩进几格
int Cut(int j, int r) noexcept {
  const float c = std::min(9.0f, static_cast<float>(r) * 0.75f);
  const float d = static_cast<float>(std::abs(j)) - (static_cast<float>(r) - c) - 0.5f;
  return d <= 0.0f ? 0 : static_cast<int>(std::lround(c - std::sqrt(std::max(0.0f, c * c - d * d))));
}

// 离容器外壁几格，外面为 -1，最多数到 4
int Depth(int i, int j, const PixelTube& t) noexcept {
  auto in = [&](int x, int y) { return std::abs(y) <= t.r && x >= Cut(y, t.r) && x < t.w - Cut(y, t.r); };
  if (!in(i, j)) return -1;
  int e = 0;
  while (e < 4 && in(i - e - 1, j) && in(i + e + 1, j) && in(i, j - e - 1) && in(i, j + e + 1)) ++e;
  return e;
}

double Wave(double t, double rate, double phase) noexcept { return std::sin(std::fmod(t * rate, 2.0 * 3.14159265358979) + phase); }

using Points = std::vector<std::array<float, 2>>;

void Line(Points& out, std::array<float, 2> to) {
  const std::array<float, 2> from = out.back();
  const float dx = to[0] - from[0], dy = to[1] - from[1];
  const int n = std::max(1, static_cast<int>(std::hypot(dx, dy) * 6.0f));
  for (int i = 1; i <= n; ++i) {
    const float k = static_cast<float>(i) / static_cast<float>(n);
    out.push_back({from[0] + dx * k, from[1] + dy * k});
  }
}

// 折线，拐角换成圆弧
Points Bend(const Points& p, float radius) {
  Points out{p.front()};
  for (size_t i = 1; i + 1 < p.size(); ++i) {
    float ux = p[i - 1][0] - p[i][0], uy = p[i - 1][1] - p[i][1], vx = p[i + 1][0] - p[i][0], vy = p[i + 1][1] - p[i][1];
    const float a = std::hypot(ux, uy), b = std::hypot(vx, vy);
    if (a < 0.5f || b < 0.5f) continue;
    ux /= a, uy /= a, vx /= b, vy /= b;
    const float k = std::min({radius, a * 0.5f, b * 0.5f});
    Line(out, {p[i][0] + ux * k, p[i][1] + uy * k});
    for (int q = 1; q <= 24; ++q) {
      const float t = static_cast<float>(q) / 24.0f, w = (1.0f - t) * (1.0f - t), e = t * t, m = 1.0f - w - e;
      // 二次曲线把控制点往里收一点，接近圆弧
      out.push_back({p[i][0] + ux * k * w + vx * k * e + (ux + vx) * k * 0.09f * m, p[i][1] + uy * k * w + vy * k * e + (uy + vy) * k * 0.09f * m});
    }
  }
  Line(out, p.back());
  return out;
}

bool SameTubes(const std::vector<PixelTube>& a, const std::vector<PixelTube>& b) noexcept {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const PixelTube& p, const PixelTube& q) {
           return p.x == q.x && p.y == q.y && p.w == q.w && p.r == q.r && p.row == q.row && p.candidate == q.candidate && p.header == q.header;
         });
}

}  // namespace

void PixelPainter::Layer::Reset(size_t n) {
  mat.assign(n, -1);
  flat.assign(n, 0);
  for (std::vector<float>* c : {&v, &nx, &ny, &a}) c->assign(n, 0.0f);
}

void PixelPainter::Put(Layer& to, int x, int y, int mat, float v, float nx, float ny, float a, bool flat) {
  x -= gx_, y -= gy_;
  if (x < 0 || y < 0 || x >= gw_ || y >= gh_) return;
  const size_t at = static_cast<size_t>(y) * gw_ + x;
  to.mat[at] = static_cast<int8_t>(mat);
  to.v[at] = v, to.nx[at] = nx, to.ny[at] = ny, to.a[at] = a, to.flat[at] = flat;
}

void PixelPainter::Pipe(Layer& to, const PixelPart& p, const Points& pts) {
  const float r = p.radius;
  const int reach = static_cast<int>(std::ceil(r));
  float l = pts[0][0], t = pts[0][1], rr = l, b = t;
  for (const auto& q : pts) l = std::min(l, q[0]), rr = std::max(rr, q[0]), t = std::min(t, q[1]), b = std::max(b, q[1]);
  const int x0 = static_cast<int>(l) - reach - 1, y0 = static_cast<int>(t) - reach - 1;
  const int w = static_cast<int>(rr) + reach + 2 - x0, h = static_cast<int>(b) + reach + 2 - y0;
  std::vector<float> best(static_cast<size_t>(w) * h, 1e9f), dx(best.size()), dy(best.size());
  for (const auto& q : pts) {
    const int cx = static_cast<int>(std::lround(q[0])), cy = static_cast<int>(std::lround(q[1]));
    for (int y = std::max(y0, cy - reach - 1); y < std::min(y0 + h, cy + reach + 2); ++y) {
      for (int x = std::max(x0, cx - reach - 1); x < std::min(x0 + w, cx + reach + 2); ++x) {
        const float ex = static_cast<float>(x) - q[0], ey = static_cast<float>(y) - q[1], d = ex * ex + ey * ey;
        const size_t at = static_cast<size_t>(y - y0) * w + (x - x0);
        if (d < best[at]) best[at] = d, dx[at] = ex, dy[at] = ey;
      }
    }
  }
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const size_t at = static_cast<size_t>(y) * w + x;
      if (best[at] <= r * r) Put(to, x0 + x, y0 + y, p.ramp, p.shade, dx[at] / (r + 0.35f), dy[at] / (r + 0.35f));
    }
  }
}

void PixelPainter::BuildTube(const PixelFrame& f, const PixelTube& t) {
  const int wall = f.theme->wall, cap = f.theme->cap;
  for (int j = -t.r; j <= t.r; ++j) {
    const float n = static_cast<float>(j) / (static_cast<float>(t.r) + 0.5f);
    for (int i = 0; i < t.w; ++i) {
      const int e = Depth(i, j, t);
      if (e < 0) continue;
      const float side = i < 4 ? -1.0f : i > t.w - 5 ? 1.0f : 0.0f;
      if (e == 0) Put(glass_, t.x + i, t.y + j, wall, 2.2f, side * 0.6f, n);
      else if (e == 1) Put(glass_, t.x + i, t.y + j, wall, 1.1f, side * 0.4f, n * 0.9f, 0.92f);
      else Put(glass_, t.x + i, t.y + j, wall, 0.4f + 1.1f * std::max(0.0f, std::fabs(n) - 0.5f), 0.0f, n * 0.6f, 0.86f);
      const int x = t.x + i - gx_, y = t.y + j - gy_;
      if (e > 0 && x >= 0 && y >= 0 && x < gw_ && y < gh_) inside_[static_cast<size_t>(y) * gw_ + x] = 1;
    }
  }
  for (int j = t.r + 1; j < t.r + 4; ++j) {
    for (int i = 0; i < t.w; ++i) {
      const int x = t.x + i - gx_, y = t.y + j - gy_;
      if (x >= 0 && y >= 0 && x < gw_ && y < gh_ && inside_[static_cast<size_t>(y) * gw_ + x] == 0) inside_[static_cast<size_t>(y) * gw_ + x] = 2;
    }
  }
  // 反光：上沿一道断开的长光、右上角两笔斜光、下沿一道淡淡的回光
  auto streak = [&](int from, int to, int j, float v, float a) {
    for (int i = from; i < to; ++i) {
      if (Depth(i, j, t) >= 1) Put(shine_, t.x + i, t.y + j, wall, v, 0, 0, a, true);
    }
  };
  streak(6, t.w / 2, -t.r + 2, 6.6f, 0.95f);
  streak(t.w / 2 + 2, t.w / 2 + 5, -t.r + 2, 5.6f, 0.9f);
  streak(t.w * 3 / 10, t.w - 8, t.r - 2, 4.4f, 0.5f);
  for (int k = 0; k < 4 && t.r >= 8 && t.w >= 24; ++k) {
    Put(shine_, t.x + t.w - 9 - k, t.y - t.r + 3 + k, wall, 5.4f, 0, 0, 0.7f, true);
    if (k < 3) Put(shine_, t.x + t.w - 7 - k, t.y - t.r + 3 + k, wall, 4.6f, 0, 0, 0.55f, true);
  }
  if (t.header) return;
  // 两端的铜帽：一道宽箍，往外收口
  const float shape[5] = {0.75f, 0.75f, 0.58f, 0.5f, 0.42f};
  for (int d = -1; d <= 1; d += 2) {
    const int start = d < 0 ? t.x + 1 : t.x + t.w - 2;
    for (int k = 0; k < 5; ++k) {
      const int hh = std::max(1, static_cast<int>(std::lround(static_cast<float>(t.r) * shape[k])));
      for (int j = -hh; j <= hh; ++j) {
        Put(front_, start + d * k, t.y + j, cap, 2.2f + (k == 0 ? 0.5f : 0.0f) - (k == 2 ? 0.9f : 0.0f), static_cast<float>(d) * (k < 2 ? 0.12f : 0.45f),
            static_cast<float>(j) / (static_cast<float>(hh) + 0.5f));
      }
    }
  }
}

void PixelPainter::BuildPart(const PixelFrame& f, const PixelPart& p, int row, int joint) {
  Points pts;
  for (const PixelPoint& q : p.points) {
    float x = 0.0f, y = 0.0f;
    if (!PlacePixel(f.tubes, q, row, joint, x, y)) return;
    pts.push_back({x, y});
  }
  Layer& to = p.front ? front_ : back_;
  const int x = pts.empty() ? 0 : static_cast<int>(std::lround(pts[0][0])), y = pts.empty() ? 0 : static_cast<int>(std::lround(pts[0][1]));
  const int wall = f.theme->wall;
  switch (p.kind) {
    case PixelPart::Kind::kPipe: Pipe(to, p, Bend(pts, p.bend)); break;
    case PixelPart::Kind::kCollar: {
      const int r = static_cast<int>(std::lround(p.radius));
      for (int k = 0; k < p.wide; ++k) {
        const float along = 0.25f * static_cast<float>(k - p.wide / 2) * 2.0f / static_cast<float>(std::max(2, p.wide - 1));
        const float v = p.shade + (k == 0 || k == p.wide - 1 ? 0.5f : 0.0f) - (k == p.wide - 1 ? 0.9f : 0.0f);
        for (int q = -r; q <= r; ++q) {
          const float n = static_cast<float>(q) / (static_cast<float>(r) + 0.5f);
          if (p.vertical) Put(to, x + q, y - p.wide / 2 + k, p.ramp, v, n, along);
          else Put(to, x - p.wide / 2 + k, y + q, p.ramp, v, along, n);
        }
      }
      break;
    }
    case PixelPart::Kind::kOrb: {
      const int r = static_cast<int>(std::lround(p.radius));
      const float rf = static_cast<float>(r);
      for (int j = -r; j <= r; ++j) {
        for (int i = -r; i <= r; ++i) {
          const float d = std::hypot(static_cast<float>(i), static_cast<float>(j));
          if (d > rf + 0.3f) continue;
          Put(glass_, x + i, y + j, wall, d > rf - 0.9f ? 2.2f : d > rf - 1.9f ? 1.1f : 0.4f, static_cast<float>(i) / (rf + 0.8f),
              static_cast<float>(j) / (rf + 0.8f), d > rf - 0.9f ? 1.0f : 0.86f);
        }
      }
      const int n = r > 10 ? 5 : 3;
      for (int k = 0; k < n; ++k) {
        const float a = (212.0f + static_cast<float>(k) * (r > 10 ? 11.0f : 16.0f)) * kPi / 180.0f;
        Put(shine_, x + static_cast<int>(std::lround(std::cos(a) * (rf - 3.0f))), y + static_cast<int>(std::lround(std::sin(a) * (rf - 3.0f))), wall, 6.6f, 0, 0, 1, true);
      }
      orbs_.push_back({x, y, &p});
      break;
    }
    case PixelPart::Kind::kChannel: {
      const int x1 = static_cast<int>(std::lround(pts[1][0])), r = static_cast<int>(std::lround(p.radius));
      for (int i = std::min(x, x1); i <= std::max(x, x1); ++i) {
        for (int j = -r; j <= r; ++j) {
          const bool edge = std::abs(j) == r;
          Put(glass_, i, y + j, wall, edge ? 2.2f : 0.4f, 0, static_cast<float>(j) / (static_cast<float>(r) + 1.0f), edge ? 1.0f : 0.86f);
        }
      }
      channels_.push_back({std::min(x, x1), std::max(x, x1), y, r});
      break;
    }
    case PixelPart::Kind::kHanger: {
      // 拼音行的牌子挂在最近一行容器上
      const PixelTube *plate = nullptr, *near = nullptr;
      for (const PixelTube& t : f.tubes) {
        if (t.header) plate = &t;
      }
      if (plate == nullptr) return;
      int left = 1 << 20, right = -(1 << 20);
      for (const PixelTube& t : f.tubes) {
        if (t.header) continue;
        const int gap = std::abs(t.y - plate->y);
        if (near == nullptr || gap < std::abs(near->y - plate->y)) near = &t, left = 1 << 20, right = -(1 << 20);
        if (t.row == near->row) left = std::min(left, t.x), right = std::max(right, t.x + t.w);
      }
      if (near == nullptr) return;
      const int d = plate->y > near->y ? 1 : -1;
      const float from = static_cast<float>(near->y + d * near->r), until = static_cast<float>(plate->y - d * plate->r);
      const float a = static_cast<float>(std::max(plate->x, left) + 8), b = static_cast<float>(std::min(plate->x + plate->w, right) - 9);
      for (const float at : {a, b}) {
        if (at == b && b - a < 6.0f) break;
        Pipe(to, p, Bend({{at, from}, {at, until}}, 0.0f));
      }
      break;
    }
    case PixelPart::Kind::kSprite: {
      const int w = static_cast<int>(p.rows[0].size()), x0 = x - w / 2;
      int fire_top = -1, fire_low = -1;
      for (size_t j = 0; j < p.rows.size(); ++j) {
        const std::string& line = p.rows[j];
        const int l = static_cast<int>(line.find_first_not_of('.')), rr = static_cast<int>(line.find_last_not_of('.'));
        for (int i = 0; i < w; ++i) {
          const char c = line[static_cast<size_t>(i)];
          if (c == '.') continue;
          const PixelKey& k = *std::find_if(p.keys.begin(), p.keys.end(), [&](const PixelKey& q) { return q.symbol == c; });
          const float nx = p.round ? (static_cast<float>(2 * i - l - rr)) / static_cast<float>(rr - l + 2) : 0.0f;
          const int gx = x0 + i, gy = y + static_cast<int>(j);
          Put(to, gx, gy, k.ramp, k.shade, std::clamp(nx + k.nx, -1.0f, 1.0f), k.ny, k.opacity, k.fire);
          if (!k.fire || gx < gx_ || gy < gy_ || gx >= gx_ + gw_ || gy >= gy_ + gh_) continue;
          if (fire_top < 0) fire_top = static_cast<int>(j);
          fire_low = static_cast<int>(j);
          fires_.push_back({static_cast<size_t>(gy - gy_) * gw_ + (gx - gx_), p.front, gx, gy, static_cast<int>(j) - fire_top, 1, k.ramp});
        }
      }
      for (Fire& q : fires_) {
        if (q.y >= y + fire_top && q.y <= y + fire_low && q.x >= x0 && q.x < x0 + w) q.tall = std::max(1, fire_low - fire_top);
      }
      break;
    }
    case PixelPart::Kind::kLight:
      lamps_.push_back({pts[0][0] - p.spread, pts[0][0] + p.spread, pts[0][1], p.height, p.reach, p.power});
      lamp_parts_.push_back(&p);
      break;
  }
}

void PixelPainter::Build(const PixelFrame& f, int width, int height) {
  theme_ = f.theme;
  tubes_ = f.tubes;
  cell_ = f.cell, width_ = width, height_ = height, origin_x_ = f.origin_x, origin_y_ = f.origin_y;
  auto down = [&](int v) { return v >= 0 ? v / cell_ : -((-v + cell_ - 1) / cell_); };
  gx_ = down(-origin_x_), gy_ = down(-origin_y_);
  gw_ = down(width - 1 - origin_x_) - gx_ + 1, gh_ = down(height - 1 - origin_y_) - gy_ + 1;
  if (static_cast<int64_t>(gw_) * gh_ > kMaxGrid) gw_ = gh_ = 0;
  const size_t n = static_cast<size_t>(gw_) * gh_;
  for (Layer* l : {&back_, &glass_, &liquid_, &front_, &shine_}) l->Reset(n);
  inside_.assign(n, 0);
  lamps_.clear(), lamp_parts_.clear(), orbs_.clear(), channels_.clear(), fires_.clear();
  if (n == 0) return;
  for (const PixelTube& t : tubes_) BuildTube(f, t);
  for (const PixelPart& p : theme_->parts) {
    EachPixelPart(tubes_, p, [&](int row, int joint) { BuildPart(f, p, row, joint); });
  }
}

// 液面往目标走一步
void PixelPainter::Step(const PixelFrame& f) {
  const size_t n = f.tubes.size();
  int selected = -1;
  for (size_t i = 0; i < n; ++i) {
    if (f.tubes[i].selected) selected = static_cast<int>(i);
  }
  const float dt = static_cast<float>(f.time - state_.time);
  const bool typed = f.content != state_.content || state_.level.size() != n;
  // 隔了一阵子、时间不走（静止画面）、换了一批候选：直接到位
  const bool gentle = !ink_.dry.empty();
  const PixelPour& pour = f.theme->pour;
  // 各段速率以默认时长为准，按主题给的时长等比放慢或加快
  const float rise = pour.rise / 0.3f, drain = 0.3f / pour.drain, linger = 1.2f / pour.linger, calm = pour.calm / 1.3f;
  const bool settle = state_.time < 0.0 || !(dt > 0.0f) || dt > 0.6f || f.theme->speed <= 0.0f;
  if (settle || typed) {
    const float ripple = !settle && typed ? 0.55f * pour.stir : 0.0f;
    state_.level.assign(n, 0.0f);
    state_.stir.assign(n, 0.0f);
    if (selected >= 0) state_.level[static_cast<size_t>(selected)] = 1.0f, state_.stir[static_cast<size_t>(selected)] = ripple;
    state_.lean.assign(n, 0.0f);
    state_.flow = -1.0f;
  } else {
    if (selected != state_.selected && selected >= 0) {
      float& now = state_.level[static_cast<size_t>(selected)];
      now = std::max(now, gentle ? 0.42f : 0.8f);  // 文字不会变色时当帧就淹过去，不等动画
      state_.stir[static_cast<size_t>(selected)] = pour.stir;
      const PixelTube& b = f.tubes[static_cast<size_t>(selected)];
      state_.flow = -1.0f;
      if (state_.selected >= 0 && static_cast<size_t>(state_.selected) < n) {
        const PixelTube& a = f.tubes[static_cast<size_t>(state_.selected)];
        float& old = state_.level[static_cast<size_t>(state_.selected)];
        if (!gentle) old = std::min(old, 0.24f);  // 立刻退到文字以下，剩下的慢慢排空
        state_.stir[static_cast<size_t>(state_.selected)] = 0.6f * pour.stir;
        if (a.row == b.row) {
          state_.lean[static_cast<size_t>(selected)] = b.x > a.x ? 1.0f : -1.0f;
          state_.lean[static_cast<size_t>(state_.selected)] = b.x > a.x ? -1.0f : 1.0f;
          state_.flow = 0.0f, state_.flow_y = static_cast<float>(b.y);
          state_.from = static_cast<float>(a.x) + static_cast<float>(a.w) * 0.5f, state_.to = static_cast<float>(b.x) + static_cast<float>(b.w) * 0.5f;
        }
      }
    }
    for (size_t i = 0; i < n; ++i) {
      float& v = state_.level[i];
      if (static_cast<int>(i) == selected) v += (1.0f - v) * (1.0f - std::exp(-dt / (0.1f * rise)));
      else v = std::max(0.0f, v - dt * (v > 0.2f ? (gentle ? 2.6f : 1.35f) * drain : 0.165f * linger));
      state_.stir[i] *= std::exp(-dt / (0.44f * calm));
    }
    if (state_.flow >= 0.0f && (state_.flow += dt / pour.flow) > 1.0f) state_.flow = -1.0f;
  }
  state_.selected = selected, state_.content = f.content, state_.time = f.time;
}

void PixelPainter::Fill(const PixelFrame& f) {
  const int m = f.theme->liquid;
  const double t = f.time;
  std::fill(liquid_.mat.begin(), liquid_.mat.end(), static_cast<int8_t>(-1));
  for (size_t k = 0; k < f.tubes.size(); ++k) {
    const PixelTube& b = f.tubes[k];
    const float lv = state_.level[k], stir = state_.stir[k];
    if (lv <= 0.02f || b.header) continue;
    const float r = static_cast<float>(b.r), full = 2.0f * r - 3.0f;
    for (int i = 2; i < b.w - 2; ++i) {
      const int edge = std::min(i - 2, b.w - 3 - i);
      const float wave = stir * (1.1f * static_cast<float>(Wave(t, 3 * kPi, i * 0.33 + static_cast<double>(k))) +
                                 0.6f * static_cast<float>(Wave(t, -2 * kPi, i * 0.15)));
      // 静下来后只剩一道宽而缓的涌浪，一整段同时抬高一格。幅度不到一格的细波取整后只会零星缺口
      const float calm = std::max(0.0f, 1.0f - stir * 4.0f) * std::max(0.0f, lv * 10.0f - 9.0f);
      const float swell = calm * 0.48f * static_cast<float>(Wave(t, -kPi / 2, i * 0.13 + static_cast<double>(k) * 1.9));
      const float tilt = state_.lean[k] * (static_cast<float>(i) / static_cast<float>(b.w) - 0.5f) * 9.0f * stir * stir;
      const float rest = r - 1.5f - lv * full * 0.8f;
      const float top = rest + (std::floor(rest) + 0.5f - rest) * calm + swell + tilt - (edge == 0 ? 0.9f : 0.0f) + wave * 0.6f * std::min(1.0f, lv * 1.6f);
      for (int j = std::max(-b.r, static_cast<int>(std::ceil(top))); j <= b.r; ++j) {
        const int e = Depth(i, j, b);
        if (e < 2) continue;
        const float y = static_cast<float>(j), d = std::max(0.0f, (y - top) / std::max(4.0f, r - top));
        float v = y < top + 1.0f ? 6.7f : y < top + 2.0f ? 5.6f
                  : 4.9f - f.theme->depth * d * std::sqrt(d) + 0.3f * static_cast<float>(Wave(t, kPi / 2, i * 0.23 + j * 0.55) + Wave(t, -kPi / 2, i * 0.11 - j * 0.4)) - (edge < 2 ? 0.8f : edge < 4 ? 0.3f : 0.0f) + (e == 2 && y > r * 0.5f ? 1.0f : 0.0f);
        Put(liquid_, b.x + i, b.y + j, m, v - (1.0f - std::min(1.0f, lv * 1.4f)), 0, 0, 1, true);
      }
    }
  }
  for (const Orb& o : orbs_) {
    const int r = static_cast<int>(std::lround(o.part->radius));
    const float rf = static_cast<float>(r), dim = r < 10 ? 0.9f : 0.0f;
    const float rest = std::floor(rf - 2.0f - o.part->level * (2.0f * rf - 4.0f)) + 0.5f;
    for (int i = -r; i <= r; ++i) {
      const float top = rest + o.part->boil * static_cast<float>(Wave(t, -kPi, i * 0.24));
      for (int j = -r; j <= r; ++j) {
        const float d = std::hypot(static_cast<float>(i), static_cast<float>(j)), y = static_cast<float>(j);
        if (d > rf - 1.9f || y < top) continue;
        const float q = d / rf;
        Put(liquid_, o.x + i, o.y + j, m, (y < top + 1.0f ? 6.5f : y < top + 2.0f ? 5.4f : 4.8f - 1.5f * q * q * q + (d > rf - 3.0f && j > 0 ? 0.9f : 0.0f)) - dim, 0, 0, 1, true);
      }
    }
    const float depth = o.part->level * (2.0f * rf - 4.0f);
    for (int k = 0; k < o.part->bubbles; ++k) {
      const float p = static_cast<float>(std::fmod(t * 4.25 + k * 5.7, 17.0));
      if (p >= depth - 3.0f) continue;
      const float x = (static_cast<float>(k) - static_cast<float>(o.part->bubbles - 1) * 0.5f) * rf * 0.36f + std::sin(p * 0.8f + static_cast<float>(k));
      Put(liquid_, o.x + static_cast<int>(std::lround(x)), o.y + static_cast<int>(std::lround(rf - 4.0f - p)), m, 7, 0, 0, 1, true);
    }
  }
  for (const auto& c : channels_) {
    for (int i = c[0]; i <= c[1]; ++i) {
      for (int j = 0; j < c[3]; ++j) Put(liquid_, i, c[2] + j, m, j == 0 ? 5.6f : 4.0f, 0, 0, 1, true);
    }
  }
  for (const Fire& q : fires_) {
    const float lick = static_cast<float>(Wave(t, 2.5 * kPi, q.x * 1.9) + Wave(t, -4 * kPi, q.x * 0.8));
    const float d = static_cast<float>(q.depth) / static_cast<float>(q.tall), rise = 0.62f - lick * 0.13f;
    (q.front ? front_ : back_).v[q.at] = d > 0.76f ? 6.6f : d > rise ? 5.0f + 0.8f * static_cast<float>(Wave(t, 1.5 * kPi, q.x * 2.3)) : d > rise - 0.2f ? 2.6f : 0.6f;
  }
}

void PixelPainter::Shade(const PixelFrame& f, const Layer& l, const std::vector<Lamp>& lamps, size_t at, int x, int y, float* rgb) const {
  const PixelRamp& ramp = f.theme->ramps[static_cast<size_t>(l.mat[at])];
  float v = l.v[at];
  if (l.flat[at] == 0) {
    const float nx = l.nx[at], ny = l.ny[at], nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
    const float px = static_cast<float>(x), py = static_cast<float>(y);
    // 天光从左上来：背光面不死黑，上沿有一点反射。半程向量已归一化
    v += f.theme->sky * std::max(0.0f, -0.45f * nx - 0.72f * ny + 0.53f * nz);
    v += 0.62f * ramp.shine * Power(std::clamp(-0.257f * nx - 0.412f * ny + 0.875f * nz, 0.0f, 1.0f), ramp.sharp);
    for (const Lamp& a : lamps) {
      const float dx = std::clamp(px, a.x0, a.x1) - px, dy = a.y - py, d2 = dx * dx + dy * dy + a.z * a.z;
      const float fall = a.power / (1.0f + d2 / (a.reach * a.reach));
      if (fall < 0.03f) continue;
      const float inv = 1.0f / std::sqrt(d2), lx = dx * inv, ly = dy * inv, lz = a.z * inv, hz = lz + 1.0f;
      const float dot = lx * nx + ly * ny + lz * nz;
      const float lit = ramp.through ? std::fabs(dot) : std::max(0.0f, dot);
      const float h = std::clamp((lx * nx + ly * ny + hz * nz) / std::sqrt(lx * lx + ly * ly + hz * hz), 0.0f, 1.0f);
      v += fall * (0.18f + 0.82f * lit) + fall * 0.28f * ramp.shine * Power(h, ramp.sharp);
    }
  }
  const int i = std::clamp(static_cast<int>(std::lround(v + Dither(x, y) * ramp.dither)), 0, 7);
  const Rgba& c = ramp.colors[static_cast<size_t>(i)];
  rgb[0] = c.r, rgb[1] = c.g, rgb[2] = c.b;
}

// 文字刻在玻璃表面，颜色看后面有没有药液
void PixelPainter::Write(const PixelFrame& f, int width, int height, std::vector<uint8_t>& out) const {
  const Rgba& rim = f.theme->ramps[static_cast<size_t>(f.theme->liquid)].colors[7];
  const float edge[3] = {static_cast<float>(rim.b), static_cast<float>(rim.g), static_cast<float>(rim.r)};
  const int m = ink_.margin;
  for (int y = 0; y < ink_.height; ++y) {
    const int oy = y - m + origin_y_, gy = (oy - origin_y_ - gy_ * cell_) / cell_;
    if (oy < 0 || oy >= height || gy < 0 || gy >= gh_) continue;
    for (int x = 0; x < ink_.width; ++x) {
      const int ox = x - m + origin_x_, gx = (ox - origin_x_ - gx_ * cell_) / cell_;
      if (ox < 0 || ox >= width || gx < 0 || gx >= gw_) continue;
      const size_t at = static_cast<size_t>(y) * ink_.stride + static_cast<size_t>(x) * 4;
      const bool wet = liquid_.mat[static_cast<size_t>(gy) * gw_ + gx] >= 0;
      const uint8_t* p = &(wet ? ink_.wet : ink_.dry)[at];
      uint8_t* o = &out[(static_cast<size_t>(oy) * width + ox) * 4];
      if (wet && f.theme->etch > 0.0f && y > 0) {
        const float above = static_cast<float>(ink_.wet[at - static_cast<size_t>(ink_.stride) + 3]) / 255.0f;
        const float k = std::max(0.0f, above - static_cast<float>(p[3]) / 255.0f) * f.theme->etch;  // 文字带光晕时，光晕里不刻
        for (int i = 0; i < 3 && k > 0.0f; ++i) o[i] = static_cast<uint8_t>(static_cast<float>(o[i]) * (1.0f - k) + edge[i] * k + 0.5f);
      }
      if (p[3] == 0) continue;
      for (int i = 0; i < 4; ++i) o[i] = static_cast<uint8_t>(std::min(255, p[i] + (o[i] * (255 - p[3]) + 127) / 255));
    }
  }
}

void PixelPainter::Draw(const PixelFrame& f, int width, int height, std::vector<uint8_t>& out) {
  if (f.theme == nullptr || out.size() < static_cast<size_t>(width) * height * 4) return;
  if (theme_ != f.theme || cell_ != f.cell || width_ != width || height_ != height || origin_x_ != f.origin_x || origin_y_ != f.origin_y ||
      !SameTubes(tubes_, f.tubes)) {
    Build(f, width, height);
  }
  if (gw_ <= 0 || gh_ <= 0) return;
  Step(f);
  Fill(f);

  const float strength = f.theme->light;
  std::vector<Lamp> lamps = lamps_;
  std::vector<Lamp> halos;
  for (size_t i = 0; i < lamps.size(); ++i) {
    const PixelPart& p = *lamp_parts_[i];
    lamps[i].power *= strength * (1.0f + p.flicker * static_cast<float>(0.55 * Wave(f.time, 3.5 * kPi, 0) + 0.45 * Wave(f.time, 6.5 * kPi, 0)));
    if (p.halo > 0.0f) halos.push_back({lamps[i].x0, lamps[i].x1, lamps[i].y, 0, p.halo, 0.8f});
  }
  for (size_t i = 0; i < f.tubes.size(); ++i) {
    const PixelTube& t = f.tubes[i];
    const float lv = state_.level[i];
    if (lv <= 0.05f) continue;
    const float l = static_cast<float>(t.x) + 6.0f, r = std::max(l, static_cast<float>(t.x + t.w) - 6.0f), y = static_cast<float>(t.y);
    lamps.push_back({l, r, y + 3.0f, 8.0f, 13.0f, strength * lv * f.theme->fill_power * (t.selected ? 1.0f : 0.55f)});
    if (t.selected) halos.push_back({l, r, y, 0, static_cast<float>(t.r) + 15.0f, lv});
  }
  if (state_.flow >= 0.0f) {
    const float x = state_.from + (state_.to - state_.from) * state_.flow;
    lamps.push_back({x - 3.0f, x + 3.0f, state_.flow_y, 8.0f, 10.0f, strength * f.theme->fill_power * 0.9f});
  }

  const Layer* order[4] = {&glass_, &liquid_, &shine_, &front_};
  const Rgba& glow = f.theme->halo;
  for (int gy = 0; gy < gh_; ++gy) {
    const int y = gy + gy_;
    for (int gx = 0; gx < gw_; ++gx) {
      const int x = gx + gx_;
      const size_t at = static_cast<size_t>(gy) * gw_ + gx;
      float c[3] = {0, 0, 0}, a = 0.0f, rgb[3];
      // 隔着玻璃看后面的东西，错开一点，也暗一点
      const bool within = inside_[at] == 1;
      const size_t from = within && gx >= 2 && inside_[at - 2] == 1 ? at - 2 : at;
      if (back_.mat[from] >= 0) {
        Shade(f, back_, lamps, from, from == at ? x : x - 2, y, rgb);
        const float k = inside_[at] != 0 ? 0.7f : 1.0f;
        a = back_.a[from];
        for (int i = 0; i < 3; ++i) c[i] = rgb[i] * k * a;
      }
      for (const Layer* l : order) {
        if (l->mat[at] < 0) continue;
        Shade(f, *l, lamps, at, x, y, rgb);
        const float k = l->a[at];
        for (int i = 0; i < 3; ++i) c[i] = rgb[i] * k + c[i] * (1.0f - k);
        a = k + a * (1.0f - k);
      }
      if (a < 0.999f && f.theme->halo_opacity > 0.0f) {
        // 空气里的光只加亮、不遮挡背后
        float h = 0.0f;
        for (const Lamp& q : halos) {
          const float dx = std::clamp(static_cast<float>(x), q.x0, q.x1) - static_cast<float>(x), dy = q.y - static_cast<float>(y);
          h += q.power * std::max(0.0f, 1.0f - std::sqrt(dx * dx + dy * dy) / q.reach);
        }
        h = std::min(1.2f, std::max(0.0f, std::round(h * 5.0f + Dither(x, y) * 0.7f) / 5.0f)) * f.theme->halo_opacity * (1.0f - a);
        c[0] += glow.r * h, c[1] += glow.g * h, c[2] += glow.b * h;
      }
      if (a <= 0.0f && c[0] < 0.5f && c[1] < 0.5f && c[2] < 0.5f) continue;
      const int x0 = std::max(0, x * cell_ + origin_x_), x1 = std::min(width, (x + 1) * cell_ + origin_x_);
      const int y0 = std::max(0, y * cell_ + origin_y_), y1 = std::min(height, (y + 1) * cell_ + origin_y_);
      const float over[4] = {c[2], c[1], c[0], a * 255.0f};
      for (int py = y0; py < y1; ++py) {
        uint8_t* o = &out[(static_cast<size_t>(py) * width + x0) * 4];
        for (int px = x0; px < x1; ++px, o += 4) {
          for (int i = 0; i < 4; ++i) o[i] = static_cast<uint8_t>(std::min(255.0f, over[i] + static_cast<float>(o[i]) * (1.0f - a) + 0.5f));
        }
      }
    }
  }
  if (!ink_.dry.empty()) Write(f, width, height, out);
}

}  // namespace suzu::render
