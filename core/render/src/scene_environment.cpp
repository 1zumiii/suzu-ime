// 环境反射与接触阴影。两者都只取决于形状、材质和环境，与灯光、时间无关，
// 所以算进 Bake 留下的那一层，之后每帧不再花时间。
#include "scene_environment.h"

#include <algorithm>
#include <cmath>

#include "scene_internal.h"

namespace suzu::render {
namespace {

constexpr float kMetalDiffuse = 0.55f;  // 金属的漫反射去掉多少。留下的部分代替拉丝把灯光散开的那一层

}  // namespace

// 把周围的光加进 steady_。Resolve 之后调用，此时法线是单位向量，rough 存的是 α²
void SceneRenderer::Reflect(const Scene& s, Box area) {
  Surface& f = surface_;
  const SceneEnvironment& env = s.environment;
  if (f.metal.empty()) return;
  const Surroundings around(s);
  const LinearColor sky = env.sky, ground = env.ground, win = env.window, amb = s.ambient;
  for (int y = area.y0; y < area.y1; ++y) {
    const size_t row = static_cast<size_t>(y) * stride_;
    for (int x = area.x0; x < area.x1; x += 4) {
      const size_t p = row + x;
      const F4 alpha = F4::Load(&f.alpha[p]);
      if (!AnyGt(alpha, 0.0f)) continue;
      const F4 metal = F4::Load(&f.metal[p]), inv = F4::Load(&f.inv_alpha[p]);
      if (!AnyGt(metal, 0.0f) && !AnyGt(0.8f, F4::Load(&f.rough[p]))) continue;  // 纸和布映不出东西
      const F4 nx = F4::Load(&f.nx[p]), ny = F4::Load(&f.ny[p]), nz = F4::Load(&f.nz[p]);
      const F4 rough = Sqrt(Sqrt(F4::Load(&f.rough[p])));
      const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
      // 拉丝的沟是横的，只在上下方向把映出的东西抹开
      const F4 mirror = F4::Load(&f.mirror[p]) * inv, brushed = metal * inv * (F4(1.0f) - mirror);
      const F4 soft = F4(0.06f + env.soft) + rough * rough * 1.1f, tall = soft + brushed * 0.3f;
      F4 nv = 1.0f;
      const Surroundings::Light at = around.At(F4::Load(xs), y + 0.5f, nx, ny, nz, soft, tall, nv);

      // 正对着时的反射率：金属是底色本身，其余是几个百分点；越斜越亮。
      // 非金属的平面本来就罩着一层均匀的反光，作者挑底色时已经看着它了：只加比正对着时更亮的部分，深色底板不会发灰
      const F4 lit = F4(1.0f) - Min(F4::Load(&f.flat[p]) * inv, 1.0f), smooth = F4(1.0f) - rough;
      const F4 glaze = Max(mirror * (alpha - metal), 0.0f) * smooth * smooth;
      const F4 edge = F4(1.0f) - Min(nv, 1.0f), edge2 = edge * edge, graze = edge2 * edge2 * edge * smooth;
      const F4 k = lit * env.intensity, cut = metal * inv * kMetalDiffuse;
      const auto add = [&](std::vector<float>& steady, std::vector<float>& base, float sky_c, float ground_c, float win_c, float amb_c) {
        const F4 own = F4::Load(&base[p]);
        const F4 light = at.up * sky_c + at.down * ground_c + at.lamp * win_c, more = Max(light - FacingLight(sky_c, ground_c), 0.0f);
        const F4 f0 = own * metal * inv;
        const F4 shine = (f0 + (metal - f0) * graze) * light + (glaze + (alpha - metal) * graze) * more;
        (F4::Load(&steady[p]) + Max(shine, 0.0f) * k - own * cut * amb_c).Store(&steady[p]);
        (own * (F4(1.0f) - cut)).Store(&base[p]);
      };
      add(steady_r_, f.r, sky.r, ground.r, win.r, amb.r);
      add(steady_g_, f.g, sky.g, ground.g, win.g, amb.g);
      add(steady_b_, f.b, sky.b, ground.b, win.b, amb.b);
    }
  }
}

// 高处的边缘挡住旁边低处的一部分天光，越贴近越暗。灯都有大小，贴着墙脚的地方也照不全，所以直接压在底色上
void SceneRenderer::Occlude(const Scene& s, Box area) {
  if (!(s.contact > 0.0f)) return;
  Surface& f = surface_;
  for (size_t i = 1; i < s.elements.size(); ++i) {
    const SceneElement& e = s.elements[i];
    const float h = ContactHeight(e);
    // 自己发光的边缘挡掉多少就补回多少
    const float k = s.contact * e.material.opacity * std::max(0.0f, 1.0f - Luma(e.material.emission));
    if (e.rect.Empty() || !(h > 0.0f) || !(k > 0.0f)) continue;
    const float reach = ContactReach(e), fade = 1.0f / reach;
    const int x0 = std::max(area.x0, static_cast<int>(e.rect.left - reach)) / 4 * 4, x1 = std::min(area.x1, static_cast<int>(e.rect.right + reach) + 1);
    const int y0 = std::max(area.y0, static_cast<int>(e.rect.top - reach)), y1 = std::min(area.y1, static_cast<int>(e.rect.bottom + reach) + 1);
    const F4 self = static_cast<float>(i);
    for (int y = y0; y < y1; ++y) {
      const size_t row = static_cast<size_t>(y) * stride_;
      for (int x = x0; x < x1; x += 4) {
        const size_t p = row + x;
        const F4 top = F4::FromInt(&f.top[p]);
        const F4 below = SelectGt(self, top, SelectGt(top, -0.5f, 1.0f, 0.0f), 0.0f);
        if (!AnyGt(below, 0.0f)) continue;
        const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
        const F4 d = Max(ShapeDistance4(e, F4::Load(xs), y + 0.5f), 0.0f);
        if (!AnyGt(reach, d)) continue;
        const F4 keep = F4(1.0f) - WallShade(d, h) * Max(F4(1.0f) - d * fade, 0.0f) * below * k;
        for (std::vector<float>* v : {&f.r, &f.g, &f.b}) (F4::Load(&(*v)[p]) * keep).Store(&(*v)[p]);
        if (!f.mirror.empty()) (F4::Load(&f.mirror[p]) * keep).Store(&f.mirror[p]);
      }
    }
  }
}

}  // namespace suzu::render
