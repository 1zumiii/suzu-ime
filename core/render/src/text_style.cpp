#include "suzu/render/text_style.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#include "suzu/render/image_ops.h"

namespace suzu::render {

bool ColorRamp::operator==(const ColorRamp& o) const noexcept {
  if (count != o.count) return false;
  for (size_t i = 0; i < static_cast<size_t>(count); ++i) {
    const Rgba &a = color[i], &b = o.color[i];
    if (at[i] != o.at[i] || a.r != b.r || a.g != b.g || a.b != b.b || a.a != b.a) return false;
  }
  return true;
}

bool ParseRamp(std::string_view text, ColorRamp& out) {
  out = {};
  ColorRamp ramp;
  while (!text.empty()) {
    const size_t end = std::min(text.find(','), text.size());
    const std::string one(text.substr(0, end));
    text.remove_prefix(std::min(end + 1, text.size()));
    if (ramp.count == 4 || one.size() < 9 || one.size() > 16 || one[0] != '#' || one[7] != '@') return false;
    if (one.find_first_not_of("0123456789abcdefABCDEF", 1) != 7 || one.find_first_not_of("0123456789.", 8) != std::string::npos) return false;
    char* stop = nullptr;
    const float at = std::strtof(one.c_str() + 8, &stop);
    const size_t i = static_cast<size_t>(ramp.count++);
    if (*stop != '\0' || !(at >= 0.0f && at <= 1.0f) || (i > 0 && at < ramp.at[i - 1])) return false;
    ramp.at[i] = at;
    ramp.color[i] = Rgba::FromHexRgb(static_cast<uint32_t>(std::strtoul(one.substr(1, 6).c_str(), nullptr, 16)));
  }
  if (ramp.count < 2) return false;
  out = ramp;
  return true;
}

namespace {

using Plane = std::vector<float>;
struct Ink { float r = 0, g = 0, b = 0, a = 0; };   // 预乘，0 到 1

Ink Straight(const Rgba& c) noexcept { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f}; }
Ink Scaled(const Ink& c, float k) noexcept { return {c.r * k, c.g * k, c.b * k, c.a * k}; }
void Over(Ink& to, const Ink& c) noexcept {
  const float k = 1.0f - c.a;
  to = {c.r + to.r * k, c.g + to.g * k, c.b + to.b * k, c.a + to.a * k};
}

// 三次方框模糊，近似高斯。radii 之和就是向外扩多远
void BoxBlur(Plane& a, int w, int h, const std::array<int, 3>& radii) {
  Plane next(a.size()), sum(static_cast<size_t>(w));
  for (const int r : radii) {
    if (r <= 0) continue;
    const float k = 1.0f / static_cast<float>(2 * r + 1);
    for (int y = 0; y < h; ++y) {
      const float* from = &a[static_cast<size_t>(y) * w];
      float* to = &next[static_cast<size_t>(y) * w];
      float s = 0.0f;
      for (int i = 0; i < std::min(r, w); ++i) s += from[i];
      for (int i = 0; i < w; ++i) {
        if (i + r < w) s += from[i + r];
        if (i - r - 1 >= 0) s -= from[i - r - 1];
        to[i] = s * k;
      }
    }
    a.swap(next);
    // 竖着也一行一行地走，内存才连续
    std::fill(sum.begin(), sum.end(), 0.0f);
    const auto add = [&](int y, float sign) {
      const float* from = &a[static_cast<size_t>(y) * w];
      for (int x = 0; x < w; ++x) sum[static_cast<size_t>(x)] += from[x] * sign;
    };
    for (int y = 0; y < std::min(r, h); ++y) add(y, 1.0f);
    for (int y = 0; y < h; ++y) {
      if (y + r < h) add(y + r, 1.0f);
      if (y - r - 1 >= 0) add(y - r - 1, -1.0f);
      float* to = &next[static_cast<size_t>(y) * w];
      for (int x = 0; x < w; ++x) to[x] = sum[static_cast<size_t>(x)] * k;
    }
    a.swap(next);
  }
}

int Reach(const std::array<int, 3>& radii) noexcept { return radii[0] + radii[1] + radii[2]; }

// 往外扩 r
Plane Grow(const Plane& ink, int w, int h, float r) {
  struct Step { int x, y; float k; };
  std::vector<Step> disc;
  const int n = static_cast<int>(std::ceil(r + 0.5f));
  for (int y = -n; y <= n; ++y) {
    for (int x = -n; x <= n; ++x) {
      const float k = std::clamp(r + 0.5f - std::sqrt(static_cast<float>(x * x + y * y)), 0.0f, 1.0f);
      if (k > 0.0f) disc.push_back({x, y, k});
    }
  }
  const auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 1.0f : ink[static_cast<size_t>(y) * w + x]; };
  Plane out(ink.size(), 0.0f);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float a = ink[static_cast<size_t>(y) * w + x];
      if (a <= 0.0f) continue;
      // 里面的点扩出去也还在边上的点的范围里
      if (a >= 1.0f && at(x - 1, y) >= 1.0f && at(x + 1, y) >= 1.0f && at(x, y - 1) >= 1.0f && at(x, y + 1) >= 1.0f) {
        out[static_cast<size_t>(y) * w + x] = 1.0f;
        continue;
      }
      for (const Step& to : disc) {
        const int tx = x + to.x, ty = y + to.y;
        if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
        float& c = out[static_cast<size_t>(ty) * w + tx];
        c = std::max(c, a * to.k);
      }
    }
  }
  return out;
}

// 挪动，空出来的地方填 fill
Plane Moved(const Plane& a, int w, int h, float dx, float dy, float fill) {
  const float fx = std::floor(dx), fy = std::floor(dy), tx = dx - fx, ty = dy - fy;
  const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
  const auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? fill : a[static_cast<size_t>(y) * w + x]; };
  Plane out(a.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int sx = x - ix, sy = y - iy;
      out[static_cast<size_t>(y) * w + x] = (at(sx, sy) * (1 - tx) + at(sx - 1, sy) * tx) * (1 - ty) + (at(sx, sy - 1) * (1 - tx) + at(sx - 1, sy - 1) * tx) * ty;
    }
  }
  return out;
}

Ink RampColor(const ColorRamp& ramp, float t) noexcept {
  size_t i = 0;
  while (static_cast<int>(i) < ramp.count - 2 && t >= ramp.at[i + 1]) ++i;
  const float span = ramp.at[i + 1] - ramp.at[i];
  const float k = span > 0.0f ? std::clamp((t - ramp.at[i]) / span, 0.0f, 1.0f) : t < ramp.at[i] ? 0.0f : 1.0f;
  const Ink a = Straight(ramp.color[i]), b = Straight(ramp.color[i + 1]);
  return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, 1.0f};
}

// 点在这一段里的渐变位置
float RampAt(const RectF& box, float angle, bool radial, float x, float y) noexcept {
  const float cx = (box.left + box.right) * 0.5f, cy = (box.top + box.bottom) * 0.5f;
  const float hw = std::max(0.5f, box.Width() * 0.5f), hh = std::max(0.5f, box.Height() * 0.5f);
  if (radial) return std::min(1.0f, std::hypot((x - cx) / hw, (y - cy) / hh));
  const float turn = angle * 3.14159265f / 180.0f, dx = std::cos(turn), dy = std::sin(turn);
  return 0.5f + ((x - cx) * dx + (y - cy) * dy) / (2.0f * (hw * std::fabs(dx) + hh * std::fabs(dy)));
}

void Blend(std::vector<uint8_t>& out, size_t at, const Ink& c) noexcept {
  if (c.a < 0.002f) return;
  uint8_t* o = &out[at * 4];
  const float k = 1.0f - c.a, v[4] = {c.b, c.g, c.r, c.a};
  for (int i = 0; i < 4; ++i) o[i] = static_cast<uint8_t>(std::min(255.0f, v[i] * 255.0f + o[i] * k + 0.5f));
}

}  // namespace

void PaintText(const uint8_t* text, int w, int h, const std::vector<TextRun>& runs, const TextStyle& style, const TextImage& image, float scale,
               std::vector<uint8_t>& back, std::vector<uint8_t>& front) {
  int x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if (text[(static_cast<size_t>(y) * w + x) * 4 + 3] == 0) continue;
      x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
    }
  }
  if (x0 >= x1 || runs.empty()) return;
  const bool lit = style.glow.on && style.glow.strength > 0.0f, inner_lit = style.inner_glow.on && style.inner_glow.strength > 0.0f;
  const auto radii = [scale](float size) { return BoxBlurRadii(size * scale * 0.5f); };
  const float edge = style.edge.Shown() ? style.edge.width * scale : 0.0f;
  const float outer = style.edge.side == EdgeSide::kOutside ? edge : style.edge.side == EdgeSide::kCenter ? edge * 0.5f : 0.0f, inner = edge - outer;
  int pad = static_cast<int>(std::ceil(outer)) + 2 + (style.blur > 0.0f ? Reach(radii(style.blur)) : 0);
  if (lit) pad = std::max(pad, Reach(radii(style.glow.size)));
  if (style.shadow.Shown()) {
    pad = std::max(pad, Reach(radii(style.shadow.blur)) + static_cast<int>(std::ceil(std::max(std::fabs(style.shadow.x), std::fabs(style.shadow.y)) * scale)) + 1);
  }
  x0 = std::max(0, x0 - pad), y0 = std::max(0, y0 - pad), x1 = std::min(w, x1 + pad), y1 = std::min(h, y1 + pad);
  const int bw = x1 - x0, bh = y1 - y0;
  const size_t n = static_cast<size_t>(bw) * bh;
  const auto source = [&](size_t i) { return (i / bw + y0) * static_cast<size_t>(w) + i % bw + x0; };
  Plane ink(n);
  for (size_t i = 0; i < n; ++i) ink[i] = text[source(i) * 4 + 3] / 255.0f;

  if (style.shadow.Shown()) {
    Plane s = Moved(ink, bw, bh, style.shadow.x * scale, style.shadow.y * scale, 0.0f);
    BoxBlur(s, bw, bh, radii(style.shadow.blur));
    const Ink c = Straight(Rgba::FromHexRgba(style.shadow.color));
    for (size_t i = 0; i < n; ++i) Blend(back, source(i), Scaled({c.r, c.g, c.b, 1.0f}, s[i] * c.a));
  }
  if (lit) {
    Plane s = ink;
    BoxBlur(s, bw, bh, radii(style.glow.size));
    const Ink c = Straight(Rgba::FromHexRgba(style.glow.color));
    const float first = c.a * std::min(style.glow.strength, 1.0f), more = c.a * std::max(style.glow.strength - 1.0f, 0.0f);
    for (size_t i = 0; i < n; ++i) Blend(back, source(i), Scaled({c.r, c.g, c.b, 1.0f}, 1.0f - (1.0f - s[i] * first) * (1.0f - s[i] * more)));
  }
  const bool whole = style.Replaces();
  if (!whole && edge <= 0.0f) return;

  // 每个点属于哪一段：渐变、图片和各段自己的颜色都要用
  std::vector<uint8_t> owner(n, 0);
  const float room = outer + 3.0f * scale;
  for (size_t r = 1; r < runs.size() && r < 256; ++r) {
    const RectF& b = runs[r].box;
    const int l = std::max(x0, static_cast<int>(b.left - room)), t = std::max(y0, static_cast<int>(b.top - room));
    const int e = std::min(x1, static_cast<int>(std::ceil(b.right + room))), d = std::min(y1, static_cast<int>(std::ceil(b.bottom + room)));
    for (int y = t; y < d; ++y) {
      for (int x = l; x < e; ++x) owner[static_cast<size_t>(y - y0) * bw + (x - x0)] = static_cast<uint8_t>(r);
    }
  }
  const auto place = [&](size_t i) { return std::pair<float, float>{static_cast<float>(i % bw + x0) + 0.5f, static_cast<float>(i / bw + y0) + 0.5f}; };

  std::vector<Ink> layer(n);
  const Ink line = Straight(Rgba::FromHexRgba(style.edge.color));
  const auto edge_color = [&](size_t i) {
    if (style.edge.ramp.count == 0) return Ink{line.r, line.g, line.b, 1.0f};
    const auto [x, y] = place(i);
    return RampColor(style.edge.ramp, RampAt(runs[owner[i]].box, style.edge.angle, false, x, y));
  };
  if (outer > 0.0f) {
    const Plane s = Grow(ink, bw, bh, outer);
    for (size_t i = 0; i < n; ++i) {
      if (s[i] > 0.0f) Over(layer[i], Scaled(edge_color(i), s[i] * line.a));
    }
  }
  if (whole) {
    std::vector<std::vector<uint8_t>> pictures(runs.size());
    if (style.fill.kind == TextPaint::kImage && image.pixels != nullptr) {
      for (size_t r = 0; r < runs.size(); ++r) {
        const float k = std::max(runs[r].box.Width() / image.width, runs[r].box.Height() / image.height);
        const int iw = std::clamp(static_cast<int>(std::lround(image.width * k)), 1, 8192), ih = std::clamp(static_cast<int>(std::lround(image.height * k)), 1, 8192);
        if (!ResizePbgraLinearLanczos3(image.pixels, image.width, image.height, iw, ih, pictures[r])) pictures[r].clear();
      }
    }
    for (size_t i = 0; i < n; ++i) {
      const uint8_t* p = &text[source(i) * 4];
      if (p[3] == 0) continue;
      const TextRun& run = runs[owner[i]];
      Ink c{run.color.r / 255.0f, run.color.g / 255.0f, run.color.b / 255.0f, 1.0f};
      const auto [x, y] = place(i);
      if (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > 6) {
        Over(layer[i], {p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f, p[3] / 255.0f});   // 彩色表情照原样
        continue;
      }
      if (style.fill.kind == TextPaint::kImage) {
        if (const std::vector<uint8_t>& pic = pictures[owner[i]]; !pic.empty()) {
          const float k = std::max(run.box.Width() / image.width, run.box.Height() / image.height);
          const int iw = std::clamp(static_cast<int>(std::lround(image.width * k)), 1, 8192), ih = static_cast<int>(pic.size() / 4 / static_cast<size_t>(iw));
          const int px = std::clamp(static_cast<int>(x - (run.box.left + run.box.right - iw) * 0.5f), 0, iw - 1);
          const int py = std::clamp(static_cast<int>(y - (run.box.top + run.box.bottom - ih) * 0.5f), 0, ih - 1);
          const uint8_t* q = &pic[(static_cast<size_t>(py) * iw + px) * 4];
          Over(c, {q[2] / 255.0f, q[1] / 255.0f, q[0] / 255.0f, q[3] / 255.0f});
        }
      } else if (style.fill.kind != TextPaint::kSolid && style.fill.ramp.count > 1) {
        c = RampColor(style.fill.ramp, RampAt(run.box, style.fill.angle, style.fill.kind == TextPaint::kRadial, x, y));
      }
      Over(layer[i], Scaled(c, p[3] / 255.0f));
    }
    // 字的里面：从外往里算，所以先取反
    Plane outside;
    if (inner_lit || style.inner_shadow.Shown() || inner > 0.0f) {
      outside.resize(n);
      for (size_t i = 0; i < n; ++i) outside[i] = 1.0f - ink[i];
    }
    const auto inside = [&](const Plane& s, const Ink& c, float strength) {
      for (size_t i = 0; i < n; ++i) {
        if (ink[i] > 0.0f) Over(layer[i], Scaled({c.r, c.g, c.b, 1.0f}, std::min(1.0f, s[i] * strength) * ink[i] * c.a));
      }
    };
    // 模糊到图边上时，外面当作还是字外
    const auto soften = [&](Plane s, float size) {
      for (float& v : s) v = 1.0f - v;
      BoxBlur(s, bw, bh, radii(size));
      for (float& v : s) v = 1.0f - v;
      return s;
    };
    if (inner_lit) inside(soften(outside, style.inner_glow.size), Straight(Rgba::FromHexRgba(style.inner_glow.color)), style.inner_glow.strength);
    if (style.inner_shadow.Shown()) {
      inside(soften(Moved(outside, bw, bh, style.inner_shadow.x * scale, style.inner_shadow.y * scale, 1.0f), style.inner_shadow.blur),
             Straight(Rgba::FromHexRgba(style.inner_shadow.color)), 1.0f);
    }
    if (inner > 0.0f) {
      const Plane s = Grow(outside, bw, bh, inner);
      for (size_t i = 0; i < n; ++i) {
        if (ink[i] > 0.0f && s[i] > 0.0f) Over(layer[i], Scaled(edge_color(i), s[i] * ink[i] * line.a));
      }
    }
    if (style.blur > 0.0f) {
      Plane one(n);
      for (float Ink::*channel : {&Ink::r, &Ink::g, &Ink::b, &Ink::a}) {
        for (size_t i = 0; i < n; ++i) one[i] = layer[i].*channel;
        BoxBlur(one, bw, bh, radii(style.blur));
        for (size_t i = 0; i < n; ++i) layer[i].*channel = one[i];
      }
    }
  }
  for (size_t i = 0; i < n; ++i) Blend(front, source(i), layer[i]);
}

}  // namespace suzu::render
