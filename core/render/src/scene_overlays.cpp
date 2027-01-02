// 描边、光环与光斑：打光之后叠到成图上的部分
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "scene_crew.h"
#include "scene_linear.h"

namespace suzu::render {

// 自己指定的投影：落在下面的形状和窗口背后，自己身上不画
template <class P>
void SceneRenderer::DrawShadow(const Scene& s, int index, std::vector<P>& out) {
  const SceneElement& e = s.elements[static_cast<size_t>(index)];
  const SceneShadow& w = e.shadow;
  if (!w.on || w.opacity <= 0.0f || e.rect.Empty()) return;
  Shadow at;
  at.dx = w.dx, at.dy = w.dy;
  const float far = w.blur + w.spread + 1.0f, soft = 0.5f / std::max(0.5f, w.blur);
  const int x0 = std::clamp(static_cast<int>(e.rect.left + w.dx - far), 0, s.width) / 4 * 4, x1 = std::min(s.width, static_cast<int>(e.rect.right + w.dx + far) + 1);
  const int y0 = std::max(0, static_cast<int>(e.rect.top + w.dy - far)), y1 = std::min(s.height, static_cast<int>(e.rect.bottom + w.dy + far) + 1);
  touched_.Add(Box{x0, y0, x1, y1});
  for (int y = y0; y < y1; ++y) {
    const float py = y + 0.5f;
    const float* noise = NoiseRow(y + 59);
    for (int x = x0; x < x1; x += 4) {
      int top[4];
      for (int i = 0; i < 4; ++i) top[i] = TopAt(x + i, y);
      if (top[0] >= index && top[1] >= index && top[2] >= index && top[3] >= index) continue;
      const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
      const F4 px = F4::Load(xs), t = Clamp(F4(0.5f) - (ShapeDistance4(e, at, px, py) - w.spread) * soft, 0.0f, 1.0f);
      const F4 own = Clamp(F4(0.5f) - ShapeDistance4(e, px, py), 0.0f, 1.0f);
      float k[4];
      (t * t * (F4(3.0f) - t * 2.0f) * (F4(1.0f) - own) * (w.opacity * e.presence)).Store(k);
      for (int i = 0; i < std::min(4, x1 - x); ++i) {
        if (top[i] >= index || k[i] <= 0.002f) continue;
        ShadeOver(&out[(static_cast<size_t>(y) * s.width + x + i) * kSpan<P>], w.color, k[i], noise[(x + i) & (kNoiseSide - 1)] * 0.4f + 0.5f);
      }
    }
  }
}

template <class P>
void SceneRenderer::DrawOutline(const Scene& s, int index, std::vector<P>& out) {
  SceneElement e = s.elements[static_cast<size_t>(index)];
  const SceneOutline o = e.outline;
  e.hole = RectF{};   // 只描外沿
  if (o.count <= 0 || o.opacity <= 0.0f || e.rect.Empty() || !(o.segmented ? o.stroke.Visible() : o.width > 0.0f)) return;
  // 居中和外部描边：把形状放大再沿里侧描
  if (o.grow > 0.0f) {
    auto w = [&](size_t i) { return (o.segmented ? o.stroke.sides[i] : o.width) * o.grow; };
    const float all = OutlineReach(o);
    e.rect = RectF{e.rect.left - w(3), e.rect.top - w(0), e.rect.right + w(1), e.rect.bottom + w(2)};
    const float more = e.shape == ShapeKind::kChamferRect ? all * 0.586f : all;
    if (e.corner > 0.0f) e.corner += more;
    for (float& c : e.corners) c = c > 0.0f ? c + more : 0.0f;
  }
  const Ramp ramp(e.rect, o.angle);
  // 被更上层的形状或模型挡住时看不见，上层还没完全显现时露出一部分
  auto shown = [&](int x, int y) {
    const int top = TopAt(x, y);
    if (top <= index) return 1.0f;
    return static_cast<size_t>(top) < s.elements.size() ? 1.0f - s.elements[static_cast<size_t>(top)].presence : 0.0f;
  };
  auto paint = [&](int x, int y, float px, float py, float k, float noise) {
    const float along = ramp.At(px, py), at = along * static_cast<float>(o.count - 1);
    int i = std::min(static_cast<int>(at), std::max(0, o.count - 2));
    if (o.placed) {
      for (i = 0; i < o.count - 2 && along >= o.stops[static_cast<size_t>(i + 1)];) ++i;
    }
    const int j = std::min(i + 1, o.count - 1);
    const float from = o.stops[static_cast<size_t>(i)], span = o.stops[static_cast<size_t>(j)] - from;
    const float t = !o.placed ? at - i : span > 0.0f ? std::clamp((along - from) / span, 0.0f, 1.0f) : along < from ? 0.0f : 1.0f;
    const Rgba &a = o.colors[static_cast<size_t>(i)], &b = o.colors[static_cast<size_t>(j)];
    if (o.bloom > 0.0f) AddBright(x, y, Mix(ToLinear(a), ToLinear(b), t), k * o.bloom);
    auto lerp = [t](uint8_t u, uint8_t v) { return static_cast<uint8_t>(u + (v - u) * t + 0.5f); };
    BlendOver(&out[(static_cast<size_t>(y) * s.width + x) * kSpan<P>], Dye<P>(Rgba{lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), 255}, o.bloom), k,
              noise * 0.4f + 0.5f);
  };
  if (o.segmented) {
    const int left = std::max(0, static_cast<int>(std::floor(e.rect.left))), right = std::min(s.width, static_cast<int>(std::ceil(e.rect.right)));
    const int top = std::max(0, static_cast<int>(std::floor(e.rect.top))), bottom = std::min(s.height, static_cast<int>(std::ceil(e.rect.bottom)));
    touched_.Add(Box{left, top, right, bottom});
    std::vector<float> cover;
    RasterizeLoops(BuildSegmentedStroke(e.rect, e.split ? e.corners : EvenCorners(e.corner), e.shape == ShapeKind::kChamferRect, o.stroke), left, top, right - left, bottom - top, cover);
    for (int y = top; y < bottom && right > left; ++y) {
      const float* noise = NoiseRow(y + 41);
      const float* row = &cover[static_cast<size_t>(y - top) * static_cast<size_t>(right - left)];
      for (int x = left; x < right; ++x) {
        const float k = row[x - left] * o.opacity * shown(x, y);
        if (k <= 0.002f) continue;
        paint(x, y, x + 0.5f, y + 0.5f, k, noise[x & (kNoiseSide - 1)]);
      }
    }
    return;
  }
  // 只走边缘一圈，跳过形状内部
  const float half_short = std::min(e.rect.Width(), e.rect.Height()) * 0.5f;
  const float corner = std::clamp(e.corner, 0.0f, half_short) + o.width + 1.0f;
  const int x0 = std::max(0, static_cast<int>(e.rect.left - 1.0f)), x1 = std::min(s.width, static_cast<int>(e.rect.right) + 2);
  const int y0 = std::max(0, static_cast<int>(e.rect.top - 1.0f)), y1 = std::min(s.height, static_cast<int>(e.rect.bottom) + 2);
  touched_.Add(Box{x0, y0, x1, y1});
  for (int y = y0; y < y1; ++y) {
    const float py = y + 0.5f, depth = std::min(py - e.rect.top, e.rect.bottom - py);
    const float side = depth < o.width + 1.0f ? e.rect.Width() : depth < corner ? corner : o.width + 1.0f;
    const int left_end = std::min(x1, static_cast<int>(e.rect.left + side) + 1);
    const int right_begin = std::max(left_end, static_cast<int>(e.rect.right - side));
    const float* noise = NoiseRow(y + 41);
    for (int x = x0; x < x1; ++x) {
      if (x == left_end) x = right_begin;
      if (x >= x1) break;
      const float open = shown(x, y);
      if (open <= 0.0f) continue;
      const float px = x + 0.5f, d = ShapeDistance(e, px, py);
      const float k = (Sat(0.5f - d) - Sat(0.5f - d - o.width)) * o.opacity * open;
      if (k <= 0.0f) continue;
      paint(x, y, px, py, k, noise[x & (kNoiseSide - 1)]);
    }
  }
}

template <class P, class C>
void SceneRenderer::Blend(const Overlay& how, size_t at, P* o, const C& c, float k, float bias) noexcept {
  if (how.show != nullptr) {
    BlendBetween(o, c, k, how.show[at] * how.through[at], bias);
  } else if (how.under) {
    BlendUnder(o, c, k, bias);
  } else if (how.hide != nullptr && how.hide[at] > 0.0f) {
    BlendBetween(o, c, k, AlphaOf(o) - how.hide[at], bias);
  } else {
    BlendOver(o, c, k, bias);
  }
  if (how.through != nullptr) how.through[at] *= 1.0f - k;
}

template <class P>
void SceneRenderer::DrawHalo(const SceneHalo& h, const Box& view, const Box& area, const Overlay& how, std::vector<P>& out) {
  if (!(h.rx > 0.0f) || !(h.ry > 0.0f) || h.opacity <= 0.0f) return;
  const Ink<P> color(h.color);
  const int y0 = std::max(area.y0, static_cast<int>(h.y - h.ry)), y1 = std::min(area.y1, static_cast<int>(h.y + h.ry) + 1);
  const size_t wide = static_cast<size_t>(view.x1 - view.x0);
  Rows(crew_.get(), y0, y1, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const float v = (y + 0.5f - h.y) / h.ry, v2 = v * v;
      if (v2 >= 1.0f) continue;
      const float half = h.rx * std::sqrt(1.0f - v2);
      const int x0 = std::max(area.x0, static_cast<int>(h.x - half)), x1 = std::min(area.x1, static_cast<int>(h.x + half) + 1);
      const float* noise = NoiseRow(y + 23);
      touched_.Add(y, x0, x1);
      for (int x = x0; x < x1; ++x) {
        const float u = (x + 0.5f - h.x) / h.rx, d = u * u + v2;
        if (d >= 1.0f) continue;
        const float k = (1.0f - std::sqrt(d)) * h.opacity;
        const float bias = noise[x & (kNoiseSide - 1)] * 0.4f + 0.5f;
        const size_t at = static_cast<size_t>(y - view.y0) * wide + static_cast<size_t>(x - view.x0);
        Blend(how, at, &out[at * kSpan<P>], color, k, bias);
      }
    }
  });
}

// 深度为 depth 的光环或光斑是不是夹在模型之间。是的话写出每个像素的比例：
// 在前面时为被更靠前的模型挡住的部分，在后面时为更靠后的模型露出来的部分
bool SceneRenderer::Mixed(const Scene& s, float depth, std::vector<float>& mask) const {
  const bool under = depth < 0.0f;
  auto beyond = [&](size_t i) { return under ? s.models[i].z < depth : s.models[i].z >= depth; };
  bool any = false;
  for (size_t i = 0; i < s.models.size(); ++i) any = any || (beyond(i) && !model_cover_[i].k.empty());
  if (!any) return false;
  const size_t w = static_cast<size_t>(s.width);
  mask.assign(w * s.height, 0.0f);
  auto each = [&](size_t i, auto&& f) {
    const ModelCover& c = model_cover_[i];
    size_t at = 0;
    for (int y = c.k.empty() ? c.box.y1 : c.box.y0; y < c.box.y1; ++y) {
      for (int x = c.box.x0; x < c.box.x1; ++x, ++at) f(x, y, mask[static_cast<size_t>(y) * w + x], c.k[at]);
    }
  };
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (beyond(i)) each(i, [](int, int, float& to, float k) { to += (1.0f - to) * k; });
  }
  if (!under) return true;
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (!beyond(i)) each(i, [](int, int, float& to, float k) { to *= 1.0f - k; });
  }
  // 候选框自己挡住的部分。只算模型的范围；几个模型重叠时不能重复算
  std::vector<char> done(mask.size(), 0);
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (!beyond(i)) continue;
    each(i, [&](int x, int y, float& to, float) {
      char& seen = done[static_cast<size_t>(y) * w + x];
      if (seen || to <= 0.0f) return;
      seen = 1;
      for (const SceneElement& e : s.elements) {
        if (!e.rect.Empty()) to *= 1.0f - Sat(0.5f - ShapeDistance(e, x + 0.5f, y + 0.5f)) * e.material.opacity;
      }
    });
  }
  return true;
}

// 光环和光斑：候选框后面的由近及远垫进去，前面的由远及近盖上来
template <class P>
void SceneRenderer::DrawOverlays(const Scene& s, float glow, std::vector<P>& out) {
  struct Item {
    float depth = 0.0f;
    const SceneHalo* halo = nullptr;
    const SceneRing* ring = nullptr;
    bool front = false;  // 光环的前半圈
  };
  // 深度相同时光斑在光环后面，不动的光斑在会动的后面
  std::vector<Item> items;
  for (const bool moving : {false, true}) {
    for (const SceneHalo& h : s.halos) {
      if (h.moving == moving) items.push_back(Item{h.z, &h});
    }
  }
  for (const SceneRing& r : s.rings) {
    items.push_back(Item{r.z - kRingReach, nullptr, &r, false});
    items.push_back(Item{r.z + kRingReach, nullptr, &r, true});
  }
  std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.depth < b.depth; });
  const size_t split = static_cast<size_t>(std::find_if(items.begin(), items.end(), [](const Item& i) { return i.depth >= 0.0f; }) - items.begin());

  std::vector<float> mask, through;
  const auto deepest = [&](float depth) {
    return std::any_of(s.models.begin(), s.models.end(), [&](const SceneModel& m) { return m.z < depth; });
  };
  // 最后面那些不动的光斑合成一层留着用
  size_t still = 0;
  while (still < split && items[still].halo != nullptr && !items[still].halo->moving && !deepest(items[still].depth)) ++still;
  if (split > still && deepest(items[split - 1].depth)) through.assign(static_cast<size_t>(s.width) * s.height, 1.0f);

  const Box whole{0, 0, s.width, s.height};
  auto draw = [&](const Item& i, const Overlay& how) {
    if (i.halo != nullptr) DrawHalo(*i.halo, whole, whole.Meet(near_view_), how, out);
    else DrawRing(s, *i.ring, i.ring->glow * glow, i.front, how, out);
  };
  // 折射的模型按前后插在中间：要先有它后面的画面，才知道折进来的是什么
  std::vector<int> clear;
  for (const int i : order_.models) if (model_cover_[static_cast<size_t>(i)].tile != nullptr) clear.push_back(i);
  const auto depth_of = [&](int i) { return s.models[static_cast<size_t>(i)].z; };
  const auto fore = static_cast<size_t>(std::find_if(clear.begin(), clear.end(), [&](int i) { return depth_of(i) >= 0.0f; }) - clear.begin());
  size_t next = fore;
  for (size_t i = split; i-- > still;) {
    while (next > 0 && depth_of(clear[next - 1]) >= items[i].depth) DrawRefraction(s, clear[--next], out);
    const bool mixed = Mixed(s, items[i].depth, mask);
    draw(items[i], Overlay{true, nullptr, mixed ? mask.data() : nullptr, through.empty() ? nullptr : through.data()});
  }
  while (next > 0) DrawRefraction(s, clear[--next], out);
  if (still > 0) {
    std::vector<SceneHalo> key;
    for (size_t i = 0; i < still; ++i) key.push_back(*items[i].halo);
    std::vector<P>& layer = std::get<std::vector<P>>(halo_layer_);
    Box box;
    for (const SceneHalo& h : key) box.Add(Fit(RectF{h.x - h.rx, h.y - h.ry, h.x + h.rx + 1.0f, h.y + h.ry + 1.0f}, s));
    box.x1 = std::min(box.x1, s.width);
    const size_t wide = static_cast<size_t>(std::max(0, box.x1 - box.x0)), size = wide * static_cast<size_t>(std::max(0, box.y1 - box.y0)) * kSpan<P>;
    constexpr bool wide_pixels = std::is_same_v<P, float>;
    if (halo_wide_ != wide_pixels || layer.size() != size || !(box == halo_box_) || !Same(key, halo_key_)) {
      layer.assign(size, P{});
      for (const SceneHalo& h : key) DrawHalo(h, box, box, Overlay{}, layer);
      halo_key_ = key, halo_box_ = box, halo_wide_ = wide_pixels;
    }
    const Box part = box.Meet(near_view_);
    if (!part.Empty()) touched_.Add(part);
    Rows(crew_.get(), part.y0, part.Empty() ? part.y0 : part.y1, [&](int first, int last) {
      for (int y = first; y < last; ++y) {
        P* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(part.x0)) * kSpan<P>];
        const P* b = &layer[(static_cast<size_t>(y - box.y0) * wide + static_cast<size_t>(part.x0 - box.x0)) * kSpan<P>];
        for (size_t i = 0; i < static_cast<size_t>(part.x1 - part.x0) * kSpan<P>; i += kSpan<P>) {
          if constexpr (std::is_same_v<P, float>) {
            const float room = 1.0f - o[i + 3];
            if (room > 0.0f && b[i + 3] > 0.0f) (F4::Load(o + i) + F4::Load(b + i) * room).Store(o + i);
          } else {
            const uint32_t room = 255u - o[i + 3];
            if (room == 0 || b[i + 3] == 0) continue;
            for (size_t c = 0; c < 4; ++c) o[i + c] = static_cast<uint8_t>(o[i + c] + (b[i + c] * room + 127u) / 255u);
          }
        }
      }
    });
  }
  next = fore;
  for (size_t i = split; i < items.size(); ++i) {
    while (next < clear.size() && depth_of(clear[next]) < items[i].depth) DrawRefraction(s, clear[next++], out);
    draw(items[i], Overlay{false, Mixed(s, items[i].depth, mask) ? mask.data() : nullptr});
  }
  while (next < clear.size()) DrawRefraction(s, clear[next++], out);
}

template <class P>
void SceneRenderer::DrawRing(const Scene& s, const SceneRing& r, float glow, bool front, const Overlay& how, std::vector<P>& out) {
  const float opacity = r.depth > 0.0f ? std::max(r.front, r.back) : front ? r.front : r.back;
  if (!(r.rx > 0.0f) || !(r.ry > 0.0f) || r.count <= 0 || opacity <= 0.0f) return;
  const int stride = (s.width + 3) / 4 * 4;
  coverage_.resize(static_cast<size_t>(stride) * s.height, 0.0f);
  spans_.assign(static_cast<size_t>(s.height), {stride, 0});
  int top = s.height, bottom = 0;
  const float ct = std::cos(r.tilt), st = std::sin(r.tilt);
  auto place = [&](float lx, float ly) { return Vec3{r.x + lx * ct - ly * st, r.y + lx * st + ly * ct, 0.0f}; };
  // 各段在接头处重叠，取最大值而不是相加，否则接头会变亮
  auto stroke = [&](const Vec3& a, const Vec3& b, float half, float k) {
    const float pad = half + 0.5f + glow;
    const int x0 = std::max(0, static_cast<int>(std::min(a.x, b.x) - pad)) / 4 * 4, x1 = std::min(s.width, static_cast<int>(std::max(a.x, b.x) + pad) + 1);
    const int y0 = std::max(0, static_cast<int>(std::min(a.y, b.y) - pad)), y1 = std::min(s.height, static_cast<int>(std::max(a.y, b.y) + pad) + 1);
    if (x1 <= x0 || y1 <= y0) return;
    const float ux = b.x - a.x, uy = b.y - a.y, len2 = std::max(1e-6f, ux * ux + uy * uy);
    // 细于一个像素时按宽度减淡
    const float core = k * std::min(1.0f, half * 2.0f);
    const float reach = std::max(half, 0.5f);
    const float along_x = ux / len2, along_y = uy / len2, limit = reach + std::max(1.0f, glow), limit2 = limit * limit;
    const float inv_glow = glow > 0.0f ? 1.0f / glow : 0.0f, soft = glow > 0.0f ? 0.5f * k : 0.0f;
    top = std::min(top, y0), bottom = std::max(bottom, y1);
    for (int y = y0; y < y1; ++y) {
      auto& span = spans_[static_cast<size_t>(y)];
      span.first = std::min(span.first, x0), span.second = std::max(span.second, x1);
      float* row = &coverage_[static_cast<size_t>(y) * stride];
      const float vy = y + 0.5f - a.y;
      for (int x = x0; x < x1; x += 4) {
        const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
        const F4 vx = F4::Load(xs) - a.x;
        const F4 t = Clamp(vx * along_x + vy * along_y, 0.0f, 1.0f);
        const F4 dx = vx - t * ux, dy = F4(vy) - t * uy;
        const F4 d2 = dx * dx + dy * dy;
        if (!AnyGt(limit2, d2)) continue;
        const F4 d = Sqrt(d2) - reach;
        const F4 g = Max(F4(1.0f) - Max(d, 0.0f) * inv_glow, 0.0f);
        const F4 c = Max(Clamp(F4(0.5f) - d, 0.0f, 1.0f) * core, g * g * soft);
        Max(F4::Load(row + x), c).Store(row + x);
      }
    }
  };

  // 某个角度上的粗细（占近处的几成）和不透明度，sn 为 1 时最近
  auto near = [&](float sn) {
    const float t = 0.5f + 0.5f * sn;
    return r.depth > 0.0f ? std::pair{1.0f - 0.6f * r.depth * (1.0f - t), r.back + (r.front - r.back) * t} : std::pair{1.0f, opacity};
  };
  const float half = r.width * 0.5f;
  const RingSteps steps = PlanRing(r, glow);
  const float dir = r.trail > 0.0f ? -1.0f : 1.0f;
  for (int i = 0; i < r.count; ++i) {
    const float head = r.start + 6.2831853f * static_cast<float>(i) / static_cast<float>(r.count);
    if (r.radial > 0.0f) {
      const float c = std::cos(head), sn = std::sin(head);
      if ((sn >= 0.0f) != front) continue;
      const auto [thick, dim] = near(sn);
      const float nx = c * r.ry, ny = sn * r.rx, k = thick * r.radial * 0.5f / std::max(1e-3f, std::sqrt(nx * nx + ny * ny));
      stroke(place(c * r.rx - nx * k, sn * r.ry - ny * k), place(c * r.rx + nx * k, sn * r.ry + ny * k), half * thick, dim);
      continue;
    }
    float c0 = std::cos(head), s0 = std::sin(head);
    for (int j = 0; j < steps.drawn; ++j) {
      const float a1 = head + dir * r.arc * static_cast<float>(j + 1) / static_cast<float>(steps.per_segment);
      const float c1 = std::cos(a1), s1 = std::sin(a1);
      if ((s0 + s1 >= 0.0f) == front) {
        const float left = r.trail == 0.0f ? 1.0f : 1.0f - static_cast<float>(j) / static_cast<float>(steps.per_segment);
        const auto [thick, dim] = near((s0 + s1) * 0.5f);
        stroke(place(c0 * r.rx, s0 * r.ry), place(c1 * r.rx, s1 * r.ry), half * thick * (0.35f + 0.65f * left), dim * left * left);
      }
      c0 = c1, s0 = s1;
    }
  }
  const LinearColor light = ToLinear(r.color);
  const Ink<P> color = Dye<P>(r.color, r.bloom);
  Rows(crew_.get(), top, bottom, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const int x0 = spans_[static_cast<size_t>(y)].first, x1 = spans_[static_cast<size_t>(y)].second;
      if (x1 <= x0) continue;
      touched_.Add(y, x0, x1);
      const float* noise = NoiseRow(y);
      float* row = &coverage_[static_cast<size_t>(y) * stride];
      const int end = y >= near_view_.y0 && y < near_view_.y1 ? std::min({x1, s.width, near_view_.x1}) : x0;  // 看不见的行也要清空
      for (int x = std::max(x0, near_view_.x0); x < end; ++x) {
        if (row[x] <= 0.0f) continue;
        const float bias = noise[x & (kNoiseSide - 1)] * 0.4f + 0.5f;
        const size_t at = static_cast<size_t>(y) * s.width + x;
        if (r.bloom > 0.0f) {
          const float seen = how.under ? 1.0f - AlphaOf(&out[at * kSpan<P>]) : how.hide != nullptr ? 1.0f - how.hide[at] : 1.0f;
          AddBright(x, y, light, row[x] * r.bloom * std::max(0.0f, seen));
        }
        Blend(how, at, &out[at * kSpan<P>], color, row[x], bias);
      }
      std::fill(row + x0, row + std::min(stride, (x1 + 3) / 4 * 4), 0.0f);
    }
  });
}

template void SceneRenderer::DrawShadow(const Scene&, int, std::vector<uint8_t>&);
template void SceneRenderer::DrawShadow(const Scene&, int, std::vector<float>&);
template void SceneRenderer::DrawOutline(const Scene&, int, std::vector<uint8_t>&);
template void SceneRenderer::DrawOutline(const Scene&, int, std::vector<float>&);
template void SceneRenderer::DrawOverlays(const Scene&, float, std::vector<uint8_t>&);
template void SceneRenderer::DrawOverlays(const Scene&, float, std::vector<float>&);

}  // namespace suzu::render
