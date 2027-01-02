#pragma once

// 模型与流星带着走的小灯，以及它们落在形状上的软影。逐像素的部分写在头文件里，供渲染的内循环展开。

#include <algorithm>
#include <cstdint>
#include <vector>

#include "scene_blur.h"
#include "simd4.h"
#include "suzu/render/scene.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {

inline bool Moving(const SceneMotion& m) noexcept { return m.period_s > 0.0f && (m.x != 0.0f || m.y != 0.0f || m.z != 0.0f); }
inline bool Moving(const ScenePulse& p) noexcept { return p.period_s > 0.0f && p.amount > 0.0f; }

inline constexpr float kBloomSpill = 14.0f;  // 模型的泛光在四周留多宽，dp
inline constexpr float kOnModel = 0.22f;     // 模型离流星很近，按这个比例收着照，免得过曝
inline constexpr float kModelLift = 9.0f;  // 模型离表面的高度，dp

void AddModelGlow(const SceneThemeGlow& t, const SceneModel& m, float scale, float brightness, std::vector<SceneGlow>& out);
void AddRingGlows(const SceneThemeGlow& t, const SceneRing& r, float scale, float brightness, bool models, std::vector<SceneGlow>& out);
void AdjustGlow(SceneThemeGlow& light, float& shadow, const SceneAdjust& a) noexcept;

class NearLight {
 public:
  struct Surface {
    F4 r, g, b, nx, ny, nz, a2, alpha, top;
  };
  NearLight(const Scene& s, const std::vector<LinearColor>& shadow);
  void Seek(int y);
  // 这一行里前面的模型盖住了多少，Seek 之后填。边缘的像素按露出来的比例打光
  std::vector<float>& Covered() noexcept { return covered_; }
  // 从 x 起的四个像素会不会变
  bool Reaches(int x) const noexcept {
    if (x + 4 > soft0_ && x < soft1_) return true;
    for (const Span& s : here_) if (x + 4 > s.x0 && x < s.x1) return true;
    return false;
  }
  // 先压上软影，再加上小灯的光。只作用于形状，模型和没有形状的地方不变
  void Apply(int x, const Surface& f, F4& r, F4& g, F4& b) const noexcept {
    const F4 on = SelectGt(f.top, -0.5f, F4(1.0f) - F4::Load(&covered_[static_cast<size_t>(x)]), 0.0f);
    if (!AnyGt(on, 0.0f)) return;
    if (shaded_ && row_.At(x).r + row_.At(x + 3).r > 1e-4f) {
      const float k[4] = {row_.At(x).r, row_.At(x + 1).r, row_.At(x + 2).r, row_.At(x + 3).r};
      const F4 keep = F4(1.0f) - Min(F4::Load(k), 1.0f) * on;
      r = r * keep, g = g * keep, b = b * keep;
    }
    if (here_.empty()) return;
    const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
    const F4 px = F4::Load(xs);
    for (const Span& span : here_) {
      if (x + 4 <= span.x0 || x >= span.x1) continue;
      const SceneGlow* l = span.glow;
      F4 dx = F4(l->position.x) - px, dy = l->position.y - py_, flat = dx * dx + dy * dy, k = l->k;
      const float dz = l->position.z;
      SceneGlow::Point a{l->position.x, l->position.y, l->k};
      for (int i = 0; i < l->tail_count; ++i) {  // 取折线上最近的一点
        const SceneGlow::Point& b = l->tail[static_cast<size_t>(i)];
        const float ux = b.x - a.x, uy = b.y - a.y, inv2 = 1.0f / std::max(1e-6f, ux * ux + uy * uy);
        const F4 ax = F4(a.x) - px, ay = a.y - py_;
        const F4 t = Clamp((ax * ux + ay * uy) * -inv2, 0.0f, 1.0f);
        const F4 tx = ax + t * ux, ty = ay + t * uy, d2 = tx * tx + ty * ty;
        k = SelectGt(flat, d2, F4(a.k) + t * (b.k - a.k), k);
        dx = SelectGt(flat, d2, tx, dx), dy = SelectGt(flat, d2, ty, dy);
        flat = Min(flat, d2);
        a = b;
      }
      const F4 fade = Max(F4(1.0f) - flat * (1.0f / (l->reach * l->reach)), 0.0f);
      if (!AnyGt(fade, 0.0f)) continue;
      int32_t top[4];
      (f.top + 1.0f).StoreInt(top);
      float m[4], brushed[4];
      for (int i = 0; i < 4; ++i) {
        const Finish& of = finish_[top[i] >= 0 && static_cast<size_t>(top[i]) < finish_.size() ? static_cast<size_t>(top[i]) : 0];
        m[i] = of.mirror, brushed[i] = of.brushed;
      }
      const F4 mirror = F4::Load(m);
      const F4 inv = F4(1.0f) / Sqrt(flat + dz * dz);
      const F4 lx = dx * inv, ly = dy * inv, lz = F4(dz) * inv, lz1 = lz + 1.0f;
      const F4 along = ly * F4::Load(brushed);   // 算高光时用：拉丝越重，竖向越不挑角度
      const F4 nl = Max(f.nx * lx + f.ny * ly + f.nz * lz, 0.0f);
      const F4 inv_h = F4(1.0f) / Sqrt(lx * lx + along * along + lz1 * lz1);
      const F4 nh = Clamp((f.nx * lx + f.ny * along + f.nz * lz1) * inv_h, 0.0f, 1.0f);
      const F4 q = nh * nh * (f.a2 - 1.0f) + 1.0f;
      const F4 h = F4(1.0f) - Min(lz1 * inv_h, 1.0f), h2 = h * h;
      const F4 e = nl * lz * lz * fade * fade * on * k;
      const F4 spec = e * f.a2 / (q * q) * (mirror + (F4(1.0f) - mirror) * h2 * h2 * h) * 0.25f * f.alpha;
      r = r + F4(l->color.r) * (f.r * e + spec);
      g = g + F4(l->color.g) * (f.g * e + spec);
      b = b + F4(l->color.b) * (f.b * e + spec);
    }
  }

  // 流星照到模型上。离得近的切面先亮，朝着光的最亮；光也会透进来一些，所以背光面不全黑
  void ApplyModel(int x, const Surface& f, F4& r, F4& g, F4& b) const noexcept {
    const F4 on = F4::Load(&covered_[static_cast<size_t>(x)]);
    if (!AnyGt(on, 0.0f)) return;
    const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
    const F4 px = F4::Load(xs);
    for (const Span& span : here_) {
      const SceneGlow* l = span.glow;
      if (!(l->around > 0.0f) || x + 4 <= span.x0 || x >= span.x1) continue;
      F4 dx = F4(l->position.x) - px, dy = l->position.y - py_, flat = dx * dx + dy * dy, k = l->around;
      for (int i = 0; i < l->tail_count; ++i) {  // 模型很小，拖尾取采样点就够
        const SceneGlow::Point& p = l->tail[static_cast<size_t>(i)];
        const F4 tx = F4(p.x) - px, ty = p.y - py_, d2 = tx * tx + ty * ty;
        k = SelectGt(flat, d2, p.around, k), dx = SelectGt(flat, d2, tx, dx), dy = SelectGt(flat, d2, ty, dy);
        flat = Min(flat, d2);
      }
      const F4 fade = Max(F4(1.0f) - flat * (1.0f / (l->reach * l->reach)), 0.0f);
      const float z = l->position.z * 0.6f, wide = l->position.z * 1.6f;
      const F4 inv = F4(1.0f) / Sqrt(flat + z * z), lx = dx * inv, ly = dy * inv, lz = F4(z) * inv;
      const F4 facing = f.nx * lx + f.ny * ly + f.nz * lz;
      const F4 nl = Max(facing * 0.75f + 0.25f, 0.0f), shine = Max(facing, 0.0f), shine2 = shine * shine, shine4 = shine2 * shine2;
      const F4 e = on * k * kOnModel * fade * fade / (F4(1.0f) + flat * (1.0f / (wide * wide)));
      const F4 spec = shine4 * shine4 * shine4 * 0.35f;
      r = r + F4(l->color.r) * e * (f.r * nl * 2.0f + spec);
      g = g + F4(l->color.g) * e * (f.g * nl * 2.0f + spec);
      b = b + F4(l->color.b) * e * (f.b * nl * 2.0f + spec);
    }
  }

 private:
  const Scene& s_;
  struct Span {
    const SceneGlow* glow;
    int x0, x1;   // 这一行能照到的列
  };
  std::vector<Span> here_;
  struct Finish {
    float mirror = 0.04f;   // 正对着时的反射率
    float brushed = 1.0f;   // 高光竖向收窄到几成
  };
  std::vector<Finish> finish_;  // 下标比形状大一
  LowRow row_;
  bool shaded_ = false;
  std::vector<float> covered_;
  float py_ = 0.0f;
  int soft0_ = 0, soft1_ = 0;  // 这一行有软影的列
};

}  // namespace suzu::render
