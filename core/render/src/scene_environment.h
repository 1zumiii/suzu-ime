#pragma once

// 环境反射与接触阴影用到的公式。只供 scene_renderer.cpp 与 scene_environment.cpp 使用。

#include <algorithm>
#include <cmath>

#include "simd4.h"
#include "suzu/render/scene.h"

namespace suzu::render {

inline constexpr float kGlaze = 0.04f;       // 塑料、玻璃、漆面正对着时的反射率
inline constexpr float kGemMirror = 0.13f;   // 宝石的折射率高，正对着也有近两成
inline float MirrorOf(const SurfaceMaterial& m) noexcept { return kGlaze + (1.0f - kGlaze) * m.reflect; }

inline F4 Smooth4(F4 t) noexcept {
  t = Clamp(t, 0.0f, 1.0f);
  return t * t * (F4(3.0f) - t * 2.0f);
}

// 环境里的一块亮处：边界随粗糙度变宽，总的光量不变，所以越宽越暗
struct BrightPatch {
  float x, y, half_w, half_h, gain;
  F4 At(F4 dx, F4 dy, F4 soft, F4 tall) const noexcept {
    const F4 u = Smooth4((F4(half_w) - Abs(dx - x)) / soft * 0.5f + 0.5f);
    const F4 v = Smooth4((F4(half_h) - Abs(dy - y)) / tall * 0.5f + 0.5f);
    return u * v * gain * (half_w / (F4(half_w) + soft)) * (half_h / (F4(half_h) + tall));
  }
};

// 从画面上一点看去，朝反射方向有多亮。眼睛在画面中心前方，所以同一块平面左右映出的方向也不同
class Surroundings {
 public:
  struct Light { F4 up, down, lamp; };  // 天光、地面、窗各占多少
  explicit Surroundings(const Scene& s) noexcept
      : far_(1.0f / (520.0f * std::max(0.1f, s.bloom_unit))), mid_x_(s.width * 0.5f), mid_y_(s.height * 0.5f),
        ct_(std::cos(s.environment.turn)), st_(std::sin(s.environment.turn)),
        window_{-0.30f, -0.52f, 0.46f * s.environment.size, 0.17f * s.environment.size, 3.2f} {}
  // 法线与视线的夹角余弦放进 nv。soft、tall 为左右、上下方向把映出的东西抹开多宽
  Light At(F4 px, float py, F4 nx, F4 ny, F4 nz, F4 soft, F4 tall, F4& nv) const noexcept {
    const F4 vx = (F4(mid_x_) - px) * far_;
    const float vy = (mid_y_ - py) * far_;
    nv = Max(nx * vx + ny * vy + nz, 0.0f);
    return Toward(nv * nx * 2.0f - vx, nv * ny * 2.0f - vy, soft, tall);
  }
  // 朝一个方向看去。rx、ry 为单位方向向右、向下的分量
  Light Toward(F4 rx, F4 ry, F4 soft, F4 tall) const noexcept {
    // 地平线附近最亮，往头顶渐暗；粗糙的面把上下混在一起
    const F4 above = Smooth4(F4(0.5f) - (ry + 0.02f) / tall * 0.5f);
    const F4 wx = rx * ct_ + ry * st_, wy = ry * ct_ - rx * st_;
    constexpr BrightPatch strip{0.78f, 0.05f, 0.05f, 0.7f, 1.4f};
    return Light{above * (F4(1.0f) - Clamp(F4(0.0f) - ry, 0.0f, 1.0f) * 0.5f),
                 (F4(1.0f) - above) * (F4(0.55f) + Clamp(ry, 0.0f, 1.0f) * 0.9f), window_.At(wx, wy, soft, tall) + strip.At(wx, wy, soft, tall)};
  }

 private:
  float far_, mid_x_, mid_y_, ct_, st_;
  BrightPatch window_;
};
// 正对着平放的面映出的亮度，光滑程度不影响它
inline float FacingLight(float sky, float ground) noexcept { return (sky + 0.55f * ground) * 0.5f; }

// 金属板并不是绝对平的：中间略微鼓起，反射才会从天光过渡到地面，拉丝则是一道道浅沟。
// 绝对平的面整块只映出一个方向，看上去就是一块纯色
struct Crown {
  bool any = false, sideways = false;  // sideways：竖着的细条，向左右两边弯
  float mid = 0.0f, slope = 0.0f, groove = 0.0f;
  Crown(const SceneElement& e, bool reflects) noexcept {
    any = reflects && e.material.metal > 0.0f && e.hole.Empty();
    if (!any) return;
    sideways = e.rect.Width() * 3.0f < e.rect.Height();
    const float half = std::max(1.0f, (sideways ? e.rect.Width() : e.rect.Height()) * 0.5f);
    mid = sideways ? (e.rect.left + e.rect.right) * 0.5f : (e.rect.top + e.rect.bottom) * 0.5f;
    slope = 0.2f * e.material.metal / half;
    groove = 0.03f * e.material.metal * (1.0f - 0.85f * e.material.reflect);
  }
  float Row(float y, float noise) const noexcept { return any && !sideways ? (y - mid) * slope + noise * groove : 0.0f; }
  float Column(float x) const noexcept { return sideways ? (x - mid) * slope : 0.0f; }
};

// 边缘高出旁边多少，和它压出的暗伸到多远。墙高的三倍以外已不到百分之三
inline float ContactHeight(const SceneElement& e) noexcept { return e.elevation + e.material.thickness; }
inline float ContactReach(const SceneElement& e) noexcept { return 3.0f * ContactHeight(e); }

// 旁边一堵高 h 的墙挡住平面上一点多少天光：墙无限长时正好是 ½(1 − d/√(d² + h²))，d 为到墙脚的距离。
// 悬空的板挡住的角度与同样高的墙相同，所以离面的高度和板厚加在一起算
inline F4 WallShade(F4 d, float h) noexcept { return F4(0.5f) - d * 0.5f / Sqrt(d * d + h * h); }

}  // namespace suzu::render
