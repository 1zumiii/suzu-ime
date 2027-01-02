// 打光。灯和形状都没动时，打好光的结果留着用：每帧只重算小灯、软影和泛光碰得到的像素。
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "ray_shadow.h"
#include "scene_crew.h"
#include "scene_glow.h"
#include "scene_internal.h"
#include "scene_linear.h"

namespace suzu::render {
namespace {

bool Same(const SceneLight& a, const SceneLight& b) noexcept {
  return a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z && a.half_w == b.half_w && a.half_h == b.half_h && a.shadow == b.shadow && render::Same(a.color, b.color);
}
bool Casts(const SceneElement& e) noexcept { return e.elevation > 0.0f && !e.shadow.on; }

// 打好光的颜色换成显示值，写成 8 位
struct Encoder {
  const float* table = EncodeTable().data();
  float dither = 0.5f, see_through = 0.0f;
  bool exact = false;

  F4 Cover(F4 alpha, F4 drop) const noexcept {
    F4 shade = Min(drop, 1.0f);
    if (see_through > 0.0f) shade = shade * Max(F4(1.0f) - alpha * (1.0f / std::max(0.05f, 1.0f - see_through)), 0.0f);
    return alpha + shade * (F4(1.0f) - alpha);
  }
  void Write(F4 r, F4 g, F4 b, F4 inv, F4 alpha, F4 cover, F4 noise, uint8_t* o, int n) const noexcept {
    const F4 bias = noise * dither + 0.5f, scale = alpha * 255.0f;
    const F4 a8 = SelectGt(cover, 0.9995f, 255.0f, SelectGt(cover, 0.0f, cover * 255.0f + bias, 0.0f));
    const auto channel = [&](F4 c, int32_t* to) {
      int32_t code[4];
      ((exact ? Clamp(c * inv, 0.0f, 1.0f) : ToneMap(c * inv)) * 4096.0f + 0.5f).StoreInt(code);
      const float v[4] = {table[code[0]], table[code[1]], table[code[2]], table[code[3]]};
      Min(F4::Load(v) * scale + bias, a8).StoreInt(to);  // 恒非负，截断即取整
    };
    int32_t vb[4], vg[4], vr[4], va[4];
    channel(b, vb), channel(g, vg), channel(r, vr), a8.StoreInt(va);
    for (int i = 0; i < n; ++i, o += 4) {
      o[0] = static_cast<uint8_t>(vb[i]), o[1] = static_cast<uint8_t>(vg[i]), o[2] = static_cast<uint8_t>(vr[i]), o[3] = static_cast<uint8_t>(va[i]);
    }
  }
  // 没有表面的地方只有投影：黑色加透明度
  void Bare(F4 drop, F4 noise, uint8_t* o, int n) const noexcept {
    const F4 d = Min(drop, 1.0f);
    if (!AnyGt(d, 0.0f)) return;
    int32_t a[4];
    SelectGt(d, 0.9995f, 255.0f, SelectGt(d, 0.0f, d * 255.0f + (noise * dither + 0.5f), 0.0f)).StoreInt(a);
    for (int i = 0; i < n; ++i) o[i * 4 + 3] = static_cast<uint8_t>(a[i]);
  }
};

// 落在窗口背后的投影，x 是 4 的倍数
template <class Box>
struct Drops {
  const std::vector<float>& at;
  const Box& box;
  F4 operator()(int x, int y) const noexcept {
    if (x < box.x0 || x >= box.x1 || y < box.y0 || y >= box.y1) return 0.0f;
    return F4::Load(&at[static_cast<size_t>(y - box.y0) * static_cast<size_t>(box.x1 - box.x0) + static_cast<size_t>(x - box.x0)]);
  }
};

}  // namespace

bool SceneRenderer::Settled(const Scene& s, bool exact) const noexcept {
  const Settling& k = settled_;
  if (!k.valid || k.width != s.width || k.height != s.height || k.exact != exact || k.linear != s.linear || k.see_through != s.see_through) return false;
  return std::equal(k.lights.begin(), k.lights.end(), s.lights.begin(), s.lights.end(), [](const SceneLight& a, const SceneLight& b) { return Same(a, b); }) &&
         std::equal(k.casts.begin(), k.casts.end(), s.elements.begin(), s.elements.end(), [](float a, const SceneElement& e) { return a == (Casts(e) ? e.elevation : 0.0f); });
}

// 灯光与投影。area 的左右边界是 4 的倍数
void SceneRenderer::Settle(const Scene& s, Box area, bool exact) {
  const Surface& f = surface_;
  const size_t n_li = s.lights.size(), n_cast = std::max<size_t>(1, n_li);  // 投影的来源；没有灯时是天光
  Settling& keep = settled_;
  keep.valid = true, keep.width = s.width, keep.height = s.height, keep.exact = exact, keep.linear = s.linear, keep.see_through = s.see_through;
  keep.lights = s.lights;
  keep.casts.clear();
  for (const SceneElement& e : s.elements) keep.casts.push_back(Casts(e) ? e.elevation : 0.0f);

  float total = Luma(s.ambient);
  for (const SceneLight& l : s.lights) total += Luma(l.color);
  // 一盏灯下一个形状的投影，每帧每行都一样的部分先算好
  struct Cast {
    size_t light;
    int index, x0, x1, mid0, mid1;
    float mid_x;
    Shadow at;
  };
  std::vector<Cast> casts;
  // 一盏灯在一行里不变的部分
  struct Beam {
    F4 x0, x1, dy, dz, dy2, dz2, r, g, b;
    const float* open;  // 没被挡住的比例
  };
  Box all;
  for (size_t j = 0; j < n_cast; ++j) {
    for (size_t i = 0; i < s.elements.size(); ++i) {
      const SceneElement& e = s.elements[i];
      if (!Casts(e)) continue;
      Cast c{j, static_cast<int>(i), 0, 0, 0, 0, 0.0f, MakeShadow(e, n_li > 0 ? &s.lights[j] : nullptr)};
      const Shadow& sh = c.at;
      c.x0 = std::clamp(static_cast<int>(sh.bounds.left), 0, s.width) / 4 * 4, c.x1 = std::min(s.width, static_cast<int>(sh.bounds.right) + 1);
      // 离左右两端够远的中段，浓度只由所在行决定（倒角、圆角都影响不到，或已完全落在影子里）
      const float inset = std::max(2.0f * sh.sigma, std::max(std::min(e.corner, std::min(e.rect.Width(), e.rect.Height()) * 0.5f), e.clip_corner) + sh.sigma);
      // 一圈的边框，中段取挖空的那部分
      const bool ring = !e.hole.Empty();
      const float from = ring ? e.hole.left + e.hole_left : e.rect.left, to = ring ? e.hole.right - e.hole_right : e.rect.right;
      c.mid0 = static_cast<int>(std::ceil((from + sh.dx + inset) / 4.0f)) * 4, c.mid1 = static_cast<int>(std::floor((to + sh.dx - inset) / 4.0f)) * 4;
      c.mid_x = sh.dx + (from + to) * 0.5f;
      if (c.x1 <= c.x0) continue;
      all.Add(Fit(sh.bounds, s));
      casts.push_back(c);
    }
  }
  if (!(all == drop_box_)) area = Box{0, 0, (s.width + 3) / 4 * 4, s.height};
  drop_box_ = all;
  const size_t drop_w = static_cast<size_t>(std::max(0, all.x1 - all.x0));
  drop_.resize(drop_w * static_cast<size_t>(std::max(0, all.y1 - all.y0)));
  const size_t count = surface_.r.size();
  lit_r_.resize(count), lit_g_.resize(count), lit_b_.resize(count);
  plain_.resize(s.linear ? 0 : count * 4);

  const Drops<Box> dropped{drop_, drop_box_};
  Encoder out;
  out.exact = exact, out.see_through = s.see_through, out.dither = hard_ ? 0.0f : 0.5f;
  const Box solid{std::max(solid_.x0, area.x0), std::max(solid_.y0, area.y0), std::min(solid_.x1, area.x1), std::min(solid_.y1, area.y1)};
  const Box drop{std::max(all.x0, area.x0), std::max(all.y0, area.y0), std::min(all.x1, area.x1), std::min(all.y1, area.y1)};
  const size_t wide = static_cast<size_t>((s.width + 3) / 4 * 4);
  const int y0 = std::min(solid.Empty() ? drop.y0 : solid.y0, drop.Empty() ? solid.y0 : drop.y0), y1 = std::max(solid.y1, drop.y1);
  Rows(crew_.get(), y0, y1, [&](int first, int last) {
    std::vector<float> lit(wide * n_cast), cast(wide);
    std::vector<Beam> beams;
    for (int y = first; y < last; ++y) {
      const bool has_solid = !solid.Empty() && y >= solid.y0 && y < solid.y1, has_drop = !drop.Empty() && y >= drop.y0 && y < drop.y1;
      if (!has_solid && !has_drop) continue;
      const size_t row = SurfaceRow(y);
      const float py = y + 0.5f;
      float* drop_row = has_drop ? drop_.data() + static_cast<size_t>(y - all.y0) * drop_w : nullptr;
      if (has_drop) std::fill(drop_row + (drop.x0 - all.x0), drop_row + (drop.x1 - all.x0), 0.0f);

      // 投影：lit 是形状落在下层表面上的遮挡；drop 是落在窗口背后的，只能以黑色加透明度表示
      if (has_solid) {
        for (size_t j = 0; j < n_cast; ++j) std::fill(&lit[j * wide] + solid.x0, &lit[j * wide] + solid.x1, 1.0f);
      }
      for (size_t at = 0; at < casts.size();) {
        const size_t j = casts[at].light;
        bool any = false;
        for (; at < casts.size() && casts[at].light == j; ++at) {
          const Cast& c = casts[at];
          const Shadow& sh = c.at;
          if (py < sh.bounds.top || py > sh.bounds.bottom) continue;
          const SceneElement& e = s.elements[static_cast<size_t>(c.index)];
          if (!any && has_drop) std::fill(cast.begin() + drop.x0, cast.begin() + drop.x1, 0.0f);
          any = true;
          const F4 mid = ShadowAt(e, sh, c.mid_x, py) * e.material.opacity;
          const bool mid_empty = !AnyGt(mid, 0.0f);
          const F4 self = static_cast<float>(c.index);
          for (int x = std::max(c.x0, area.x0); x < std::min(c.x1, area.x1); x += 4) {
            const bool flat = x >= c.mid0 && x < c.mid1;
            if (flat && mid_empty) {
              x = c.mid1 - 4;
              continue;
            }
            F4 k = mid;
            const auto shape = [&] {
              if (flat) return;
              const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
              k = ShadowAt(e, sh, F4::Load(xs), py) * e.material.opacity;
            };
            if (has_solid && x >= solid.x0 && x < solid.x1) {
              const F4 below = self - F4::FromInt(&f.top[row + static_cast<size_t>(x)]);  // 大于 0：表面在这个形状之下
              if (!AnyGt(below, 0.0f) && !AnyGt(1.0f, F4::Load(&f.alpha[row + static_cast<size_t>(x)]))) continue;
              shape();
              float* l = &lit[j * wide + static_cast<size_t>(x)];
              SelectGt(below, 0.0f, Min(F4::Load(l), F4(1.0f) - k), F4::Load(l)).Store(l);
            } else {
              shape();
            }
            if (!has_drop) continue;
            float* to = &cast[static_cast<size_t>(x)];
            Max(F4::Load(to), k).Store(to);
          }
        }
        if (!any || !has_drop || total <= 0.0f) continue;
        const float share = n_li > 0 ? Luma(s.lights[j].color) / total : kSkyShare;
        for (int x = drop.x0; x < drop.x1; ++x) drop_row[x - all.x0] += cast[static_cast<size_t>(x)] * share;
      }
      if (!has_solid) continue;
      if (rays_ != nullptr) for (size_t j = 0; j < n_li; ++j) rays_->Row(j, y, solid.x0, solid.x1, &lit[j * wide]);

      const float* noise = NoiseRow(y + 5);
      beams.clear();
      for (size_t j = 0; j < n_li; ++j) {
        const SceneLight& l = s.lights[j];
        const float dy = std::clamp(py, l.position.y - l.half_h, l.position.y + l.half_h) - py, dz = std::max(1.0f, l.position.z);
        beams.push_back(Beam{l.position.x - l.half_w, l.position.x + l.half_w, dy, dz, dy * dy, dz * dz, l.color.r, l.color.g, l.color.b, &lit[j * wide]});
      }
      // 这一行各通道的起点，加上 x 就是像素
      const auto at = [row](const std::vector<float>& v) { return v.data() + row; };
      const float *alphas = at(f.alpha), *nxs = at(f.nx), *nys = at(f.ny), *nzs = at(f.nz), *roughs = at(f.rough), *reds = at(f.r), *greens = at(f.g), *blues = at(f.b);
      const float *steady[3] = {at(steady_r_), at(steady_g_), at(steady_b_)}, *inverse = at(f.inv_alpha);
      float *to_r = lit_r_.data() + row, *to_g = lit_g_.data() + row, *to_b = lit_b_.data() + row;
      const Beam *from = beams.data(), *till = from + beams.size();
      for (int x = solid.x0; x < solid.x1; x += 4) {
        const size_t p = row + static_cast<size_t>(x);
        const F4 alpha = F4::Load(alphas + x);
        if (!AnyGt(alpha, 0.0f)) continue;
        F4 r = F4::Load(steady[0] + x), g = F4::Load(steady[1] + x), b = F4::Load(steady[2] + x);
        const F4 nx = F4::Load(nxs + x), ny = F4::Load(nys + x), nz = F4::Load(nzs + x);
        const F4 a2 = F4::Load(roughs + x), base_r = F4::Load(reds + x), base_g = F4::Load(greens + x), base_b = F4::Load(blues + x);
        const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
        const F4 px = F4::Load(xs);
        for (const Beam* l = from; l != till; ++l) {
          // 面光源取离该像素最近的一点作代表
          const F4 dx = Clamp(px, l->x0, l->x1) - px;
          const F4 inv_r = F4(1.0f) / Sqrt(dx * dx + l->dy2 + l->dz2);
          const F4 lx = dx * inv_r, ly = l->dy * inv_r, lz = l->dz * inv_r, lz1 = lz + 1.0f;
          const F4 nl = Max(nx * lx + ny * ly + nz * lz, 0.0f);
          const F4 inv_h = F4(1.0f) / Sqrt(lx * lx + ly * ly + lz1 * lz1);
          const F4 nh = Clamp((nx * lx + ny * ly + nz * lz1) * inv_h, 0.0f, 1.0f);
          const F4 q = nh * nh * (a2 - 1.0f) + 1.0f;
          const F4 h = F4(1.0f) - Min(lz1 * inv_h, 1.0f);
          const F4 h2 = h * h;
          const F4 fresnel = F4(0.04f) + F4(0.96f) * h2 * h2 * h;
          const F4 e = nl * lz * lz * F4::Load(l->open + x);
          const F4 spec = e * a2 / (q * q) * fresnel * 0.25f * alpha;
          r = r + l->r * (base_r * e + spec);
          g = g + l->g * (base_g * e + spec);
          b = b + l->b * (base_b * e + spec);
        }
        r.Store(to_r + x), g.Store(to_g + x), b.Store(to_b + x);
        if (s.linear) continue;
        out.Write(r, g, b, F4::Load(inverse + x), alpha, out.Cover(alpha, dropped(x, y)), F4::Load(&noise[(x + 12) & (kNoiseSide - 1)]), &plain_[p * 4], 4);
      }
    }
  });
}

// 画好底板和模型，叠加各层之前的样子
void SceneRenderer::Shade(const Scene& s, bool exact, bool blooms, std::vector<uint8_t>& image) {
  const Surface& f = surface_;
  const Drops<Box> dropped{drop_, drop_box_};
  Encoder out;
  out.exact = exact, out.see_through = s.see_through, out.dither = hard_ ? 0.0f : 0.5f;
  const auto pixel = [&](int x, int y) { return (static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)); };
  const auto room = [&](int x) { return std::min(4, s.width - x); };

  const Box bare = drop_box_.Meet(near_view_), full = solid_.Meet(near_view_);

  // 形状以外只有投影
  Rows(crew_.get(), bare.y0, bare.y1, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const float* noise = NoiseRow(y + 5);
      const bool solid = y >= solid_.y0 && y < solid_.y1;
      if (s.linear) touched_.Add(y, bare.x0, bare.x1);
      for (int x = bare.x0; x < std::min(s.width, bare.x1); x += 4) {
        if (solid && x >= solid_.x0 && x < solid_.x1) x = solid_.x1;
        if (x >= s.width || x >= bare.x1) break;
        const F4 d = Min(dropped(x, y), 1.0f);
        if (!s.linear) out.Bare(d, F4::Load(&noise[(x + 12) & (kNoiseSide - 1)]), &image[pixel(x, y) * 4], room(x));
        else if (AnyGt(d, 0.0f)) LayRow(&canvas_[pixel(x, y) * 8], 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, d, 0.0f, exact, room(x));
      }
    }
  });

  Rows(crew_.get(), full.y0, full.y1, [&](int first, int last) {
    NearLight near(s, soft_shadow_);
    std::vector<float> bloom_row(blooms ? static_cast<size_t>((s.width + 3) / 4 * 4) : 0);
    for (int y = first; y < last; ++y) {
      const size_t row = SurfaceRow(y);
      const float* noise = NoiseRow(y + 5);
      near.Seek(y);
      CoverRow(s, y, near.Covered());
      const bool bloom_here = blooms && BloomRow(s, y, bloom_row);
      if (s.linear) touched_.Add(y, full.x0, full.x1);
      for (int x = full.x0; x < std::min(s.width, full.x1); x += 4) {
        const size_t p = row + static_cast<size_t>(x);
        const F4 alpha = F4::Load(&f.alpha[p]);
        if (!AnyGt(alpha, 0.0f)) {
          const F4 d = Min(dropped(x, y), 1.0f);
          if (!AnyGt(d, 0.0f)) continue;
          if (!s.linear) out.Bare(d, F4::Load(&noise[(x + 12) & (kNoiseSide - 1)]), &image[pixel(x, y) * 4], room(x));
          else LayRow(&canvas_[pixel(x, y) * 8], 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, d, 0.0f, exact, room(x));
          continue;
        }
        const bool reached = near.Reaches(x), shines = bloom_here && AnyGt(F4::Load(&bloom_row[static_cast<size_t>(x)]), 0.0f);
        if (!s.linear && !reached && !shines) {
          std::copy_n(&plain_[p * 4], room(x) * 4, &image[pixel(x, y) * 4]);
          continue;
        }
        F4 r = F4::Load(&lit_r_[p]), g = F4::Load(&lit_g_[p]), b = F4::Load(&lit_b_[p]);
        if (reached) {
          const NearLight::Surface at{F4::Load(&f.r[p]), F4::Load(&f.g[p]), F4::Load(&f.b[p]), F4::Load(&f.nx[p]), F4::Load(&f.ny[p]), F4::Load(&f.nz[p]), F4::Load(&f.rough[p]), alpha, F4::FromInt(&f.top[p])};
          near.Apply(x, at, r, g, b);
          near.ApplyModel(x, at, r, g, b);
        }
        if (shines) {
          float lr[4], lg[4], lb[4];
          r.Store(lr), g.Store(lg), b.Store(lb);
          for (int i = 0; i < room(x); ++i) AddBrightModel(x + i, y, LinearColor{lr[i], lg[i], lb[i]}, bloom_row[static_cast<size_t>(x + i)]);
        }
        const F4 cover = out.Cover(alpha, dropped(x, y)), inv = F4::Load(&f.inv_alpha[p]);
        if (s.linear) {
          const F4 model = exact ? F4(0.0f) : SelectGt(F4::FromInt(&f.top[p]), static_cast<float>(s.elements.size()) - 0.5f, 1.0f, 0.0f);
          LayRow(&canvas_[pixel(x, y) * 8], b, g, r, inv, alpha, cover, model, exact, room(x));
        } else {
          out.Write(r, g, b, inv, alpha, cover, F4::Load(&noise[(x + 12) & (kNoiseSide - 1)]), &image[pixel(x, y) * 4], room(x));
        }
      }
    }
  });
}

}  // namespace suzu::render
