#include "scene_glow.h"

#include "scene_refract.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {
namespace {

constexpr size_t kMaxGlows = 6;       // 主题可能来自别人：小灯太多时后面的不亮
constexpr float kReach = 4.5f;        // 照射半径是高度的几倍，再远已不到百分之一
constexpr float kMaxShadowSlope = 0.6f, kSoftness = 0.3f;
constexpr float kClearShadow = 0.5f;  // 光能透过去，影子浅一些

bool Dark(const LinearColor& c) noexcept { return !(c.r > 0.0f || c.g > 0.0f || c.b > 0.0f); }
int LowSize(int v) noexcept { return (v + kLow - 1) / kLow; }

SceneGlow Make(const SceneThemeGlow& t, float x, float y, float scale, float brightness) {
  SceneGlow g{};
  g.position = Vec3{x, y, std::max(1.0f, t.height * scale)};
  g.color = LinearColor{t.color.r * brightness, t.color.g * brightness, t.color.b * brightness};
  g.reach = g.position.z * kReach;
  return g;
}

}  // namespace

void AddModelGlow(const SceneThemeGlow& t, const SceneModel& m, float scale, float brightness, std::vector<SceneGlow>& out) {
  if (m.z >= 0.0f && !Dark(t.color) && brightness > 0.0f && out.size() < kMaxGlows) out.push_back(Make(t, m.x, m.y, scale, brightness));
}

void AddRingGlows(const SceneThemeGlow& t, const SceneRing& r, float scale, float brightness, bool models, std::vector<SceneGlow>& out) {
  if (Dark(t.color) || !(brightness > 0.0f)) return;
  const float ct = std::cos(r.tilt), st = std::sin(r.tilt);
  const auto point = [&](float a, float fade) {
    const float lx = std::cos(a) * r.rx, sn = std::sin(a), ly = sn * r.ry;
    const float in_front = std::clamp((sn + 0.3f) / 0.6f, 0.0f, 1.0f);  // 绕到形状后面就照不到正面
    return SceneGlow::Point{r.x + lx * ct - ly * st, r.y + lx * st + ly * ct, fade * fade * in_front * in_front * (3.0f - 2.0f * in_front),
                            models ? fade * fade : 0.0f};
  };
  for (int i = 0; i < r.count && out.size() < kMaxGlows; ++i) {
    const float head = r.start + 6.2831853f * static_cast<float>(i) / static_cast<float>(r.count);
    const SceneGlow::Point first = point(head, 1.0f);
    SceneGlow g = Make(t, first.x, first.y, scale, brightness);
    g.k = first.k, g.around = first.around;
    float most = std::max(g.k, g.around);
    if (r.trail != 0.0f) {
      g.tail_count = static_cast<int>(g.tail.size());
      for (int j = 0; j < g.tail_count; ++j) {
        const float at = static_cast<float>(j + 1) / static_cast<float>(g.tail_count);
        g.tail[static_cast<size_t>(j)] = point(head + (r.trail > 0.0f ? -1.0f : 1.0f) * r.arc * at, 1.0f - at);
        most = std::max(most, g.tail[static_cast<size_t>(j)].k);
      }
    }
    if (most > 0.0f) out.push_back(g);
  }
}

void AdjustGlow(SceneThemeGlow& light, float& shadow, const SceneAdjust& a) noexcept {
  light.color = LinearColor{light.color.r * a.light, light.color.g * a.light, light.color.b * a.light};
  light.pulse.period_s = a.speed > 0.0f ? light.pulse.period_s / a.speed : 0.0f;
  shadow = std::min(1.0f, shadow * a.shadow);
}

NearLight::NearLight(const Scene& s, const std::vector<LinearColor>& shadow)
    : s_(s), row_(shadow, LowSize(s.width), LowSize(s.height)), shaded_(!shadow.empty()), covered_(static_cast<size_t>(s.width) + 4, 0.0f) {
  finish_.push_back(Finish{});                 // 没有形状的地方不会用到
  for (const SceneElement& e : s.elements) finish_.push_back(Finish{0.04f + 0.96f * e.material.reflect, 1.0f - 0.75f * e.material.metal});
}

void NearLight::Seek(int y) {
  py_ = y + 0.5f;
  here_.clear();
  soft0_ = soft1_ = 0;
  for (const SceneGlow& g : s_.glows) {
    float x0 = g.position.x, x1 = x0, y0 = g.position.y, y1 = y0;
    for (int i = 0; i < g.tail_count; ++i) {
      const SceneGlow::Point& p = g.tail[static_cast<size_t>(i)];
      x0 = std::min(x0, p.x), x1 = std::max(x1, p.x), y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
    }
    const float dy = py_ - std::clamp(py_, y0, y1), left = g.reach * g.reach - dy * dy;
    if (left <= 0.0f) continue;
    const float half = std::sqrt(left);
    here_.push_back(Span{&g, static_cast<int>(std::floor(x0 - half)), static_cast<int>(std::ceil(x1 + half)) + 1});
  }
  if (!shaded_) return;
  row_.Seek(y);
  int first = 0, last = LowSize(s_.width);
  while (first < last && !(row_.Cell(first).r > 0.0f)) ++first;
  while (last > first && !(row_.Cell(last - 1).r > 0.0f)) --last;
  if (last > first) soft0_ = (first - 1) * kLow, soft1_ = (last + 1) * kLow;
}

void SceneRenderer::CoverRow(const Scene& s, int y, std::vector<float>& row, bool clear) const {
  std::fill(row.begin(), row.end(), 0.0f);
  for (size_t i = 0; i < model_cover_.size() && i < s.models.size(); ++i) {
    const ModelCover& c = model_cover_[i];
    if (s.models[i].z < 0.0f || y < c.box.y0 || y >= c.box.y1) continue;
    for (const bool glass : {false, true}) {
      if (glass && (!clear || c.tile == nullptr)) continue;
      const std::vector<float>* k = glass ? &c.tile->clear : &c.k;
      if (k->empty()) continue;
      const float* from = &(*k)[static_cast<size_t>(y - c.box.y0) * static_cast<size_t>(c.box.x1 - c.box.x0)];
      for (int x = c.box.x0; x < c.box.x1; ++x) row[static_cast<size_t>(x)] = std::max(row[static_cast<size_t>(x)], std::min(1.0f, from[x - c.box.x0]));
    }
  }
}

// 模型的轮廓和光环的前半圈，沿最亮那盏灯的方向错开后一起模糊
void SceneRenderer::CastSoftShadows(const Scene& s) {
  soft_shadow_.clear();
  float lift = 0.0f;
  const bool traced = rays_ != nullptr;  // 模型的影子已经追踪过，不再叠一层近似的
  for (const SceneModel& m : s.models) if (!traced && m.shadow > 0.0f && m.z >= 0.0f) lift = std::max(lift, m.lift);
  for (const SceneRing& r : s.rings) if (r.shadow > 0.0f) lift = std::max(lift, r.lift);
  if (lift <= 0.0f) return;
  const int w = LowSize(s.width), h = LowSize(s.height);
  std::vector<LinearColor>& low = low_shadow_;
  low.assign(static_cast<size_t>(w) * h, LinearColor{});
  const auto brightest = std::max_element(s.lights.begin(), s.lights.end(), [](const SceneLight& a, const SceneLight& b) {
    return a.color.g < b.color.g;
  });
  const auto shift = [&](float at, float light, float height) {
    return std::clamp((at - light) / std::max(1.0f, brightest->position.z), -kMaxShadowSlope, kMaxShadowSlope) * height;
  };
  // 按面积分给相邻四格
  const auto put = [&](float x, float y, float height, float area) {
    if (brightest != s.lights.end()) x += shift(x, brightest->position.x, height), y += shift(y, brightest->position.y, height);
    else y += 0.3f * height;
    const float fx = x / kLow - 0.5f, fy = y / kLow - 0.5f;
    const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
    const float u = fx - ix, v = fy - iy, k = area / (kLow * kLow);
    const float part[4] = {(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v};
    for (int i = 0; i < 4; ++i) {
      const int cx = ix + (i & 1), cy = iy + (i >> 1);
      if (cx >= 0 && cx < w && cy >= 0 && cy < h) low[static_cast<size_t>(cy) * w + cx].r += part[i] * k;
    }
  };
  for (size_t i = 0; !traced && i < s.models.size() && i < model_cover_.size(); ++i) {
    const SceneModel& m = s.models[i];
    const ModelCover& c = model_cover_[i];
    if (!(m.shadow > 0.0f) || m.z < 0.0f || (c.k.empty() && c.tile == nullptr)) continue;
    const int cw = c.box.x1 - c.box.x0;
    for (int y = c.box.y0; y < c.box.y1; y += 2) {  // 隔点取样，之后还要模糊
      for (int x = c.box.x0; x < c.box.x1; x += 2) {
        const size_t at = static_cast<size_t>(y - c.box.y0) * cw + (x - c.box.x0);
        float k = c.k.empty() ? 0.0f : c.k[at];
        if (c.tile != nullptr) k += c.tile->clear[at] * kClearShadow;
        if (k > 0.0f) put(x + 1.0f, y + 1.0f, m.lift, 4.0f * k * m.shadow);
      }
    }
  }
  for (const SceneRing& r : s.rings) {
    if (!(r.shadow > 0.0f) || !(r.rx > 0.0f) || !(r.ry > 0.0f) || r.radial > 0.0f || r.count <= 0) continue;
    const float ct = std::cos(r.tilt), st = std::sin(r.tilt);
    const int steps = std::clamp(static_cast<int>(3.1415927f * std::max(r.rx, r.ry) / kLow), 8, 4096);
    const float da = 3.1415927f / static_cast<float>(steps);
    const float gap = 6.2831853f / static_cast<float>(r.count);
    for (int i = 0; i < steps; ++i) {
      const float a = da * (static_cast<float>(i) + 0.5f), cs = std::cos(a), sn = std::sin(a);
      if (float in = std::fmod(a - r.start, gap); (in < 0.0f ? in + gap : in) > r.arc) continue;
      const float lx = cs * r.rx, ly = sn * r.ry;
      const float length = da * std::sqrt(sn * sn * r.rx * r.rx + cs * cs * r.ry * r.ry);
      put(r.x + lx * ct - ly * st, r.y + lx * st + ly * ct, r.lift, length * r.width * r.front * r.shadow);
    }
  }
  const float sigma = lift * kSoftness / kLow;
  soft_shadow_ = low;
  Blur(soft_shadow_, w, h, sigma, bloom_.room, crew_.get());
}

bool FitMargins(int width, int height, size_t max_pixels, CanvasMargins& m) noexcept {
  constexpr int kMaxSide = 8192;
  auto fits = [&](const CanvasMargins& c) {
    const int64_t w = int64_t{width} + c.left + c.right, h = int64_t{height} + c.top + c.bottom;
    return w <= kMaxSide && h <= kMaxSide && static_cast<uint64_t>(w * h) <= max_pixels;
  };
  if (fits(m)) return false;
  CanvasMargins best{};
  float lo = 0.0f, hi = 1.0f;
  for (int i = 0; i < 16; ++i) {
    const float k = (lo + hi) * 0.5f;
    const CanvasMargins c{static_cast<int>(m.left * k), static_cast<int>(m.top * k), static_cast<int>(m.right * k),
                          static_cast<int>(m.bottom * k)};
    if (fits(c)) lo = k, best = c;
    else hi = k;
  }
  m = best;
  return true;
}

}  // namespace suzu::render
