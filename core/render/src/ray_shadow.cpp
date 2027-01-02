#include "ray_shadow.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "scene_internal.h"
#include "simd4.h"
#include "surface_maps.h"

namespace suzu::render {
namespace {

constexpr float kClearPass = 0.5f;    // 透光的部分挡住一半
constexpr float kLeastLight = 0.06f;  // 灯至少当作这么大，点光源的影子也不起锯齿。按高度的比例
constexpr float kFaint[2] = {0.14f, 0.22f};  // 灯斜到这个程度，光已经很弱，影子渐渐淡掉，再斜就不算
constexpr float kFull = 65535.0f;
constexpr int kRays = 4;              // 每格几条；相邻四格取的点各不相同，合起来是十六条

bool SamePose(const SceneModel& a, const SceneModel& b) noexcept {
  return a.mesh == b.mesh && a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y && a.rotation.z == b.rotation.z && a.squash.x == b.squash.x && a.squash.y == b.squash.y && a.squash.z == b.squash.z &&
         a.bend_x == b.bend_x && a.bend_z == b.bend_z && a.perspective == b.perspective;
}
bool SameCast(const SceneModel& a, const SceneModel& b) noexcept {
  return SamePose(a, b) && a.x == b.x && a.y == b.y && a.z == b.z && a.radius == b.radius && a.opacity == b.opacity && Same(a.refract, b.refract);
}
bool SameLight(const SceneLight& a, const SceneLight& b) noexcept {
  return a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z && a.half_w == b.half_w && a.half_h == b.half_h && a.shadow == b.shadow;
}
bool Inside(const PixelArea& a, int x, int y) noexcept { return x >= a.x0 && x < a.x1 && y >= a.y0 && y < a.y1; }

// 发光面上的十六个点，横竖都分得匀。按 (i + i / 4) % 4 分给相邻的四格
std::array<std::array<Vec3, kRays>, 4> LightPoints() noexcept {
  std::array<std::array<Vec3, kRays>, 4> out{};
  std::array<size_t, 4> n{};
  for (int i = 0; i < 16; ++i) {
    const int turned = ((i & 1) << 3) | ((i & 2) << 1) | ((i & 4) >> 1) | ((i & 8) >> 3);
    const size_t to = static_cast<size_t>((i + i / 4) % 4);
    out[to][n[to]++] = Vec3{(static_cast<float>(i) + 0.5f) / 8.0f - 1.0f, (static_cast<float>(turned) + 0.5f) / 8.0f - 1.0f, 0.0f};
  }
  return out;
}

}  // namespace

bool RayShadows::Wanted(const Scene& s) noexcept {
  return !s.models.empty() && std::any_of(s.lights.begin(), s.lights.end(), [](const SceneLight& l) { return l.shadow > 0.0f; });
}

RayShadows::Caster RayShadows::Stand(const Scene& s, const SceneModel& m, const std::vector<Caster>& before) {
  Caster c;
  const auto posed = [&](const std::vector<Caster>& all) {
    const auto at = std::find_if(all.begin(), all.end(), [&](const Caster& x) { return SamePose(x.from, m); });
    return at == all.end() ? nullptr : &*at;
  };
  const Caster* same = posed(casters_);
  if (same == nullptr) same = posed(before);
  if (same != nullptr) {
    c.tree = same->tree, c.low = same->low, c.high = same->high;
  } else {
    Mesh now;
    std::vector<Vec3> normals;
    PoseVertices(*m.mesh, m, now.positions, normals);
    now.indices = m.mesh->indices, now.parts = m.mesh->parts;
    // 只是转了个方向或者拉长了，树照用，换上新的位置就行
    auto tree = std::find_if(trees_.begin(), trees_.end(), [&](const auto& t) { return t.first == m.mesh || t.first->indices == m.mesh->indices; });
    if (tree == trees_.end()) {
      if (trees_.size() >= 12) trees_.erase(trees_.begin());
      trees_.emplace_back(m.mesh, m.mesh->tracer != nullptr ? m.mesh->tracer : MeshTracer::Build(*m.mesh, false));
      tree = trees_.end() - 1;
    }
    c.tree = tree->second->Moved(now);
    c.low = Vec3{1e9f, 1e9f, 1e9f}, c.high = Vec3{-1e9f, -1e9f, -1e9f};
    for (const Vec3& v : now.positions) {
      c.low = Vec3{std::min(c.low.x, v.x), std::min(c.low.y, v.y), std::min(c.low.z, v.z)};
      c.high = Vec3{std::max(c.high.x, v.x), std::max(c.high.y, v.y), std::max(c.high.z, v.z)};
    }
  }
  c.from = m, c.z = m.z * s.bloom_unit;
  c.lo = Vec3{m.x + c.low.x * m.radius, m.y - c.high.y * m.radius, c.z + c.low.z * m.radius};
  c.hi = Vec3{m.x + c.high.x * m.radius, m.y - c.low.y * m.radius, c.z + c.high.z * m.radius};
  for (const Mesh::Part& p : m.mesh->parts) {
    const bool lacy = p.maps != nullptr && (p.maps->cutoff >= 0.0f || p.maps->blend);  // 苔藓、叶子这类镂空的薄片不挡光
    const float pass = lacy ? 1.0f : m.refract.on && (p.glass.on || !m.mesh->Transmits()) ? kClearPass : 0.0f;
    c.pass.push_back(1.0f - (1.0f - pass) * m.opacity * p.material.opacity);
  }
  return c;
}

// 一个模型的影子最多落到哪里。lowest 为最低的表面
PixelArea RayShadows::Fall(const SceneLight& l, const Caster& c, float lowest) noexcept {
  const float top = std::min(c.hi.z, l.position.z * 0.96f), reach = std::max(0.0f, top - lowest) / std::max(1e-3f, l.position.z - top);
  const float w = std::max(l.half_w, l.position.z * kLeastLight), h = std::max(l.half_h, l.position.z * kLeastLight);
  const auto low = [&](float at, float light) { return std::min(at, at + (at - light) * reach); };
  const auto high = [&](float at, float light) { return std::max(at, at + (at - light) * reach); };
  const auto whole = [](float v) { return static_cast<int>(std::clamp(v, -30000.0f, 30000.0f)); };
  return PixelArea{whole(low(c.lo.x, l.position.x + w)) - 2, whole(low(c.lo.y, l.position.y + h)) - 2, whole(high(c.hi.x, l.position.x - w)) + 3, whole(high(c.hi.y, l.position.y - h)) + 3};
}

float RayShadows::Open(const Sheet& sheet, const Spot& at, int pattern, float unit) const noexcept {
  static const std::array<std::array<Vec3, kRays>, 4> points = LightPoints();
  const SceneLight& l = sheet.light;
  const Vec3 p{static_cast<float>(at.x) + 0.5f, static_cast<float>(at.y) + 0.5f, at.z};
  const float up = l.position.z - p.z;
  if (up <= 1.0f) return 1.0f;
  const float w = std::max(l.half_w, l.position.z * kLeastLight), h = std::max(l.half_h, l.position.z * kLeastLight);
  const float dx = std::clamp(p.x, l.position.x - w, l.position.x + w) - p.x, dy = std::clamp(p.y, l.position.y - h, l.position.y + h) - p.y;
  const float near = l.position.z / std::sqrt(dx * dx + dy * dy + l.position.z * l.position.z);
  const float fade = std::clamp((near - kFaint[0]) / (kFaint[1] - kFaint[0]), 0.0f, 1.0f);
  if (fade <= 0.0f) return 1.0f;

  std::array<const Caster*, 32> block{};
  size_t n = 0;
  for (size_t i = 0; i < casters_.size() && n < block.size(); ++i) {
    const Caster& c = casters_[i];
    // 候选框和前面的模型不会被后面的挡住
    if ((at.kind != kBehind && c.from.z < 0.0f) || c.hi.z <= p.z || !Inside(sheet.falls[i], at.x, at.y)) continue;
    block[n++] = &c;
  }
  if (n == 0) return 1.0f;
  // 离开表面一点再出发，免得碰到自己
  const float lift = 0.6f + 0.35f * unit, nz = std::sqrt(std::max(0.0f, 1.0f - at.nx * at.nx - at.ny * at.ny));
  const Vec3 from{p.x + at.nx * lift, p.y + at.ny * lift, p.z + std::max(nz, 0.35f) * lift};
  std::array<int32_t, 32> last;
  last.fill(-1);
  float sum = 0.0f, all = 0.0f;
  for (const Vec3& k : points[static_cast<size_t>(pattern)]) {
    const Vec3 to{l.position.x + k.x * w - from.x, l.position.y + k.y * h - from.y, l.position.z - from.z};
    const float face = to.z / std::sqrt(Dot(to, to)), weight = face * face * face;
    float pass = 1.0f;
    for (size_t i = 0; i < n && pass > 0.0f; ++i) {
      const Caster& c = *block[i];
      if (from.z >= c.hi.z) continue;
      const float inv = 1.0f / c.from.radius;
      const Vec3 o{(from.x - c.from.x) * inv, (c.from.y - from.y) * inv, (from.z - c.z) * inv}, d{to.x * inv, -to.y * inv, to.z * inv};
      pass = std::min(pass, c.tree->Pass(o, d, c.pass, last[i]));
    }
    sum += pass * weight, all += weight;
  }
  return all > 0.0f ? 1.0f - fade * (1.0f - sum / all) : 1.0f;
}

PixelArea RayShadows::Trace(const Scene& s, const ShadowGround& g, PixelArea fresh, Crew* crew) {
  const int cell = std::clamp(static_cast<int>(std::lround(s.bloom_unit * 2.0f)), 2, 8);
  const bool anew = s.width != width_ || s.height != height_ || cell != cell_;
  const PixelArea whole{0, 0, s.width, s.height};
  unit_ = s.bloom_unit;
  if (anew) {
    width_ = s.width, height_ = s.height, cell_ = cell, w_ = (s.width + cell - 1) / cell, h_ = (s.height + cell - 1) / cell;
    spots_.clear(), sheets_.clear();
  }
  const size_t count = static_cast<size_t>(w_) * static_cast<size_t>(h_);

  // 每格挑一个像素作代表，靠中间的优先
  std::vector<char> turned(!fresh.Empty() && !anew ? count : 0, 0);
  if (anew) fresh = whole;
  fresh = fresh.Meet(whole);
  if (!fresh.Empty()) {
    std::vector<Spot> now = spots_;
    now.resize(count);
    const auto look = [&](int x, int y, Spot& o) {
      if (!Inside(g.box, x, y) || x >= s.width || y >= s.height) return false;
      const size_t p = static_cast<size_t>(y - g.box.y0) * static_cast<size_t>(g.stride) + static_cast<size_t>(x - g.box.x0);
      if (g.alpha[p] < 0.02f) return false;
      const int top = g.top[p];
      o = Spot{g.deep[p], g.nx[p], g.ny[p], static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<uint8_t>(top < 0 ? kBehind : top >= g.elements ? kFront : kSlab)};
      return true;
    };
    Rows(crew, fresh.y0 / cell, (fresh.y1 + cell - 1) / cell, [&](int first, int last) {
      for (int cy = first; cy < last; ++cy) {
        for (int cx = fresh.x0 / cell; cx < (fresh.x1 + cell - 1) / cell; ++cx) {
          Spot& o = now[static_cast<size_t>(cy) * static_cast<size_t>(w_) + static_cast<size_t>(cx)];
          const int x = cx * cell, y = cy * cell, mid = cell / 2;
          o = Spot{};
          if (look(x + mid, y + mid, o)) continue;
          for (int i = 0; i < 4; ++i) if (look(x + (i & 1) * (cell - 1), y + (i >> 1) * (cell - 1), o)) break;
        }
      }
    });
    for (size_t i = 0; i < turned.size(); ++i) turned[i] = now[i].kind != spots_[i].kind || now[i].x != spots_[i].x || now[i].y != spots_[i].y || std::fabs(now[i].z - spots_[i].z) > 0.25f;
    spots_ = std::move(now);
  }
  float lowest = 0.0f;
  for (const Spot& p : spots_) if (p.kind != kNone) lowest = std::min(lowest, p.z);

  // 挡光的模型。没动的沿用
  std::vector<Caster> before = std::move(casters_);
  casters_.clear();
  std::vector<char> moved;
  for (const SceneModel& m : s.models) {
    if (m.mesh == nullptr || m.mesh->indices.empty() || !(m.radius > 0.0f)) continue;
    const size_t i = casters_.size();
    const bool same = i < before.size() && SameCast(before[i].from, m);
    casters_.push_back(same ? before[i] : Stand(s, m, before));
    moved.push_back(!same);
  }
  const bool recast = before.size() != casters_.size();

  const bool resized = sheets_.size() != s.lights.size();
  sheets_.resize(s.lights.size());
  PixelArea changed;
  for (size_t j = 0; j < s.lights.size(); ++j) {
    Sheet& sheet = sheets_[j];
    const SceneLight& l = s.lights[j];
    const bool on = l.shadow > 0.0f && std::max({l.color.r, l.color.g, l.color.b}) > 0.0f;
    const bool all = anew || resized || recast || on != sheet.on || !SameLight(l, sheet.light);
    sheet.light = l, sheet.on = on;
    if (!on) {
      if (all) changed.Add(whole);
      continue;
    }
    std::vector<PixelArea> redo;
    std::vector<PixelArea>& falls = sheet.falls;
    falls.clear();
    for (size_t i = 0; i < casters_.size(); ++i) {
      falls.push_back(Fall(l, casters_[i], lowest));
      if (moved[i] && !all) redo.push_back(falls.back()), redo.push_back(Fall(l, before[i], lowest));
    }
    if (!all && redo.empty() && fresh.Empty()) continue;
    std::vector<float> now(count, 1.0f);
    const auto stale = [&](size_t i) {
      const Spot& p = spots_[i];
      return p.kind != kNone && (all || (!turned.empty() && turned[i]) || std::any_of(redo.begin(), redo.end(), [&](const PixelArea& a) { return Inside(a, p.x, p.y); }));
    };
    const auto trace = [&](int cx, int cy, size_t i) { now[i] = 1.0f - l.shadow * (1.0f - Open(sheet, spots_[i], (cx & 1) + (cy & 1) * 2, unit_)); };
    // 先隔一格算一格，余下的如果上下左右都一样就跟着，不一样才追踪
    for (const int turn : {0, 1}) {
      Rows(crew, 0, h_, [&](int first, int last) {
        for (int cy = first; cy < last; ++cy) {
          for (int cx = (cy + turn) & 1; cx < w_; cx += 2) {
            const size_t i = static_cast<size_t>(cy) * static_cast<size_t>(w_) + static_cast<size_t>(cx);
            if (spots_[i].kind == kNone) continue;
            if (turn == 0) {
              if (stale(i)) trace(cx, cy, i);
              else now[i] = sheet.open[i];
              continue;
            }
            const size_t wide = static_cast<size_t>(w_);
            if (cx == 0 || cy == 0 || cx == w_ - 1 || cy == h_ - 1) {
              if (stale(i)) trace(cx, cy, i);
              else now[i] = sheet.open[i];
              continue;
            }
            const size_t round[4] = {i - 1, i + 1, i - wide, i + wide};
            if (!stale(i) && std::none_of(std::begin(round), std::end(round), stale)) {
              now[i] = sheet.open[i];
              continue;
            }
            const float value = now[i - 1];
            const bool agree = std::all_of(std::begin(round), std::end(round), [&](size_t k) {
              return spots_[k].kind == spots_[i].kind && std::fabs(spots_[k].z - spots_[i].z) < 1.0f && std::fabs(now[k] - value) < 1e-4f;
            });
            if (agree) now[i] = value;
            else trace(cx, cy, i);
          }
        }
      });
    }
    PixelArea touched = all ? whole : fresh;
    if (!all) {
      for (int cy = 0; cy < h_; ++cy) {
        for (int cx = 0; cx < w_; ++cx) {
          const size_t i = static_cast<size_t>(cy) * static_cast<size_t>(w_) + static_cast<size_t>(cx);
          if (now[i] != sheet.open[i]) touched.Add(PixelArea{(cx - 1) * cell, (cy - 1) * cell, (cx + 2) * cell, (cy + 2) * cell});
        }
      }
    }
    sheet.open = std::move(now);
    sheet.look.assign(count, kMixed);
    for (int cy = 0; cy < h_; ++cy) {
      for (int cx = 0; cx < w_; ++cx) {
        const size_t i = static_cast<size_t>(cy) * static_cast<size_t>(w_) + static_cast<size_t>(cx);
        if (spots_[i].kind == kNone) continue;
        bool even = true, level = cx > 0 && cy > 0 && cx < w_ - 1 && cy < h_ - 1;
        for (int dy = -1; dy <= 1 && (even || level); ++dy) {
          for (int dx = -1; dx <= 1 && (even || level); ++dx) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= w_ || y >= h_) continue;
            const size_t k = static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x);
            const bool same = spots_[k].kind == spots_[i].kind && std::fabs(spots_[k].z - spots_[i].z) < static_cast<float>(cell);
            level = level && same;
            even = even && (spots_[k].kind == kNone || (same && std::fabs(sheet.open[k] - sheet.open[i]) < 1e-4f));
          }
        }
        sheet.look[i] = even ? kEven : level ? kLevel : kMixed;
      }
    }
    touched = touched.Meet(whole);
    if (sheet.fine.size() != static_cast<size_t>(s.width) * static_cast<size_t>(s.height)) sheet.fine.assign(static_cast<size_t>(s.width) * static_cast<size_t>(s.height), kFull);
    Rows(crew, touched.y0, touched.y1, [&](int first, int last) {
      for (int y = first; y < last; ++y) Widen(sheet, g, y, touched.x0, touched.x1);
    });
    changed.Add(touched);
  }
  if (changed.Empty()) return changed;
  return PixelArea{std::max(0, changed.x0) / 4 * 4, std::max(0, changed.y0), (std::min(s.width, changed.x1) + 3) / 4 * 4, std::min(s.height, changed.y1)};
}

void RayShadows::Row(size_t light, int y, int x0, int x1, float* open) const noexcept {
  const Sheet& sheet = sheets_[light];
  if (!sheet.on || y >= height_) return;
  const uint16_t* from = &sheet.fine[static_cast<size_t>(y) * static_cast<size_t>(width_)];
  for (int x = x0; x < std::min(x1, width_); ++x) open[x] *= static_cast<float>(from[x]) * (1.0f / kFull);
}

// 把一行格子放大成像素
void RayShadows::Widen(Sheet& sheet, const ShadowGround& g, int y, int x0, int x1) const noexcept {
  uint16_t* to = &sheet.fine[static_cast<size_t>(y) * static_cast<size_t>(width_)];
  std::fill(to + x0, to + x1, static_cast<uint16_t>(kFull));
  if (y < g.box.y0 || y >= g.box.y1) return;
  x0 = std::max(x0, g.box.x0), x1 = std::min(x1, g.box.x1);
  const auto pack = [](float v) { return static_cast<uint16_t>(std::clamp(v, 0.0f, 1.0f) * kFull + 0.5f); };
  const float inv = 1.0f / static_cast<float>(cell_), tol = static_cast<float>(cell_) * 1.5f;
  const int cy = y / cell_;
  const float fy = (static_cast<float>(y - cy * cell_) + 0.5f) * inv - 0.5f, wy[3] = {0.25f - fy * 0.5f, 0.5f, 0.25f + fy * 0.5f};
  const size_t row = static_cast<size_t>(y - g.box.y0) * static_cast<size_t>(g.stride);
  for (int x = x0; x < x1;) {
    const int cx = x / cell_, till = std::min((cx + 1) * cell_, x1);
    const size_t c = static_cast<size_t>(cy) * static_cast<size_t>(w_) + static_cast<size_t>(cx);
    if (sheet.look[c] == kEven) {
      std::fill(to + x, to + till, pack(sheet.open[c]));
      x = till;
      continue;
    }
    const bool level = sheet.look[c] == kLevel;
    float column[3] = {};
    for (int i = 0; level && i < 3; ++i) {
      const float* at = &sheet.open[c + static_cast<size_t>(i) - 1];
      column[i] = *(at - w_) * wy[0] + *at * wy[1] + *(at + w_) * wy[2];
    }
    // 四周九格，同一类的高度才比得上
    float high[3][4], lit[3][4];
    uint8_t kinds[3][4];
    for (int i = 0; i < 3; ++i) {
      for (int k = 0; k < 4; ++k) {
        const int xx = cx + k - 1, yy = cy + i - 1;
        const size_t at = static_cast<size_t>(yy) * static_cast<size_t>(w_) + static_cast<size_t>(xx);
        const bool in = k < 3 && xx >= 0 && xx < w_ && yy >= 0 && yy < h_;
        high[i][k] = in ? spots_[at].z : 0.0f, lit[i][k] = in ? sheet.open[at] : 0.0f, kinds[i][k] = in ? spots_[at].kind : kNone;
      }
    }
    std::array<F4, 3> zs{F4(0.0f), F4(0.0f), F4(0.0f)}, opens = zs;
    int asked = -1;
    for (; x < till; ++x) {
      const size_t p = row + static_cast<size_t>(x - g.box.x0);
      if (g.alpha[p] <= 0.0f) continue;
      const int top = g.top[p], kind = top < 0 ? kBehind : top >= g.elements ? kFront : kSlab;
      if (level && kind == spots_[c].kind && std::fabs(g.deep[p] - spots_[c].z) < tol) {
        const float fx = (static_cast<float>(x - cx * cell_) + 0.5f) * inv - 0.5f;
        to[x] = pack(column[0] * (0.25f - fx * 0.5f) + column[1] * 0.5f + column[2] * (0.25f + fx * 0.5f));
        continue;
      }
      if (kind != asked) {
        asked = kind;
        for (size_t i = 0; i < 3; ++i) {
          float z[4];
          for (int k = 0; k < 4; ++k) z[k] = kinds[i][k] == kNone ? 1e9f : kinds[i][k] == kind ? high[i][k] : high[i][k] + 1e6f;
          zs[i] = F4::Load(z), opens[i] = F4::Load(lit[i]);
        }
      }
      const float fx = (static_cast<float>(x - cx * cell_) + 0.5f) * inv - 0.5f, across[4] = {0.25f - fx * 0.5f, 0.5f, 0.25f + fx * 0.5f, 0.0f};
      const F4 wx = F4::Load(across), z = g.deep[p];
      F4 sum = 0.0f, all = 0.0f;
      for (size_t i = 0; i < 3; ++i) {
        const F4 away = Abs(zs[i] - z), weight = SelectGt(away, tol, 0.0f, wx * wy[i] * (F4(1.0f) - away * (0.75f / tol)));
        sum = sum + weight * opens[i], all = all + weight;
      }
      float a[4], b[4];
      sum.Store(a), all.Store(b);
      const float total = b[0] + b[1] + b[2];
      if (total > 1e-4f) {
        to[x] = pack((a[0] + a[1] + a[2]) / total);
        continue;
      }
      // 四周没有同一个面上的，单独追踪这一个像素
      const Spot own{g.deep[p], g.nx[p], g.ny[p], static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<uint8_t>(kind)};
      to[x] = pack(1.0f - sheet.light.shadow * (1.0f - Open(sheet, own, (x & 1) + (y & 1) * 2, unit_)));
    }
  }
}

}  // namespace suzu::render
