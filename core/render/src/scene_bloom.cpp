// 泛光：把画面里真正发亮的地方按线性亮度收集起来，分几个尺度模糊，再加回成图。
// 光只会让背后更亮，不会挡住背后，所以只加颜色、不加透明度。
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "scene_blur.h"
#include "scene_linear.h"

namespace suzu::render {
namespace {

struct Scale {
  float sigma, weight;  // sigma 为 dp
};
constexpr Scale kTight{1.6f, 0.5f};
constexpr std::array<Scale, 2> kWide{{{4.0f, 0.3f}, {9.0f, 0.2f}}};  // 散得开的再缩小一半算
constexpr float kOnSource = 0.25f;   // 散出的光落回模型自己身上的比例，全加回去会把切面洗白
constexpr float kKnee = 0.35f;       // 模型上越亮的地方散出的光越多，暗处几乎没有
constexpr float kEdgeFade = 7.0f;    // 靠近画布边缘时收掉，dp，免得切出一条边
constexpr float kFaint = 0.0006f;

const std::array<float, 256>& DecodeTable() {
  static const std::array<float, 256> table = [] {
    std::array<float, 256> t{};
    for (int i = 0; i < 256; ++i) t[static_cast<size_t>(i)] = ToLinear(Rgba{static_cast<uint8_t>(i), 0, 0, 255}).r;
    return t;
  }();
  return table;
}

}  // namespace

bool SceneRenderer::StartBloom(const Scene& s) {
  const bool any = std::any_of(s.sprites.begin(), s.sprites.end(), [](const SceneSprite& p) { return p.bloom > 0.0f; }) ||
                   std::any_of(s.particles.begin(), s.particles.end(), [](const SceneParticles& p) { return p.bloom > 0.0f; }) ||
                   std::any_of(s.models.begin(), s.models.end(), [](const SceneModel& m) { return m.bloom > 0.0f; }) ||
                   std::any_of(s.rings.begin(), s.rings.end(), [](const SceneRing& r) { return r.bloom > 0.0f; }) ||
                   std::any_of(s.elements.begin(), s.elements.end(), [](const SceneElement& e) { return e.outline.bloom > 0.0f; });
  bright_w_ = any ? (s.width + kLow - 1) / kLow : 0;
  bright_.assign(static_cast<size_t>(bright_w_) * ((s.height + kLow - 1) / kLow), LinearColor{});
  return any;
}

void SceneRenderer::AddBright(int x, int y, const LinearColor& c, float k) noexcept {
  AddScaled(bright_[static_cast<size_t>(y / kLow) * bright_w_ + x / kLow], c, k / (kLow * kLow));
}

bool SceneRenderer::BloomRow(const Scene& s, int y, std::vector<float>& row) const {
  bool any = false;
  for (size_t i = 0; i < model_cover_.size() && i < s.models.size(); ++i) {
    const ModelCover& c = model_cover_[i];
    if (!(s.models[i].bloom > 0.0f) || s.models[i].z < 0.0f || c.k.empty() || y < c.box.y0 || y >= c.box.y1) continue;
    if (!any) std::fill(row.begin(), row.end(), 0.0f);
    any = true;
    const float* from = &c.k[static_cast<size_t>(y - c.box.y0) * static_cast<size_t>(c.box.x1 - c.box.x0)];
    for (int x = c.box.x0; x < c.box.x1; ++x) row[static_cast<size_t>(x)] = std::max(row[static_cast<size_t>(x)], from[x - c.box.x0] * s.models[i].bloom);
  }
  return any;
}

void SceneRenderer::AddBrightModel(int x, int y, const LinearColor& lit, float k) noexcept {
  const float l = Luma(lit);
  if (l > 0.0f) AddBright(x, y, lit, k * l / (l + kKnee));
}

template <class P>
void SceneRenderer::AddBloom(const Scene& s, std::vector<P>& out) {
  const int all_w = bright_w_, all_h = static_cast<int>(bright_.size()) / std::max(1, all_w);
  if (all_w <= 0 || all_h <= 0) return;
  // 只算有光的地方和光散得到的四周
  const auto reach = [](float sigma) {
    const std::array<int, 3> r = BoxBlurRadii(sigma);
    return r[0] + r[1] + r[2];
  };
  const float unit = s.bloom_unit / kLow;
  const PixelArea lights = Filled(bright_, all_w, all_h, std::max(reach(kTight.sigma * unit), reach(kWide.back().sigma * unit * 0.5f) * 2) + 4);
  if (lights.Empty()) return;
  const int w = lights.x1 - lights.x0, h = lights.y1 - lights.y0;
  std::vector<LinearColor>&sum = bloom_.sum, &source = bloom_.source;
  CutOut(bright_, all_w, lights, source), sum = source;
  Blur(sum, w, h, kTight.sigma * unit, bloom_.room, crew_.get());
  const int hw = (w + 1) / 2, hh = (h + 1) / 2;
  std::vector<LinearColor>&half = bloom_.half, &wide = bloom_.wide, &one = bloom_.one;
  half.assign(static_cast<size_t>(hw) * hh, LinearColor{}), wide.assign(half.size(), LinearColor{});
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) AddScaled(half[static_cast<size_t>(y / 2) * hw + x / 2], source[static_cast<size_t>(y) * w + x], 0.25f);
  }
  for (const Scale& at : kWide) {
    one = half;
    Blur(one, hw, hh, at.sigma * s.bloom_unit / (2 * kLow), bloom_.room, crew_.get());
    for (size_t i = 0; i < one.size(); ++i) AddScaled(wide[i], one[i], at.weight);
  }
  Rows(crew_.get(), 0, h, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      // 双线性放大一倍：离得近的格占四分之三
      const int y0 = y / 2, y1 = std::clamp(y % 2 == 0 ? y0 - 1 : y0 + 1, 0, hh - 1);
      for (int x = 0; x < w; ++x) {
        const int x0 = x / 2, x1 = std::clamp(x % 2 == 0 ? x0 - 1 : x0 + 1, 0, hw - 1);
        LinearColor& to = sum[static_cast<size_t>(y) * w + x];
        to = LinearColor{to.r * kTight.weight, to.g * kTight.weight, to.b * kTight.weight};
        AddScaled(to, wide[static_cast<size_t>(y0) * hw + x0], 0.5625f);
        AddScaled(to, wide[static_cast<size_t>(y0) * hw + x1], 0.1875f);
        AddScaled(to, wide[static_cast<size_t>(y1) * hw + x0], 0.1875f);
        AddScaled(to, wide[static_cast<size_t>(y1) * hw + x1], 0.0625f);
      }
    }
  });
  const float fade = kEdgeFade * s.bloom_unit / kLow;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int cx = x + lights.x0, cy = y + lights.y0;
      const float edge = std::min({cx, cy, all_w - 1 - cx, all_h - 1 - cy}) / std::max(1.0f, fade);
      if (edge >= 1.0f) continue;
      LinearColor& c = sum[static_cast<size_t>(y) * w + x];
      const float k = edge * edge * (3.0f - 2.0f * edge);
      c = LinearColor{c.r * k, c.g * k, c.b * k};
    }
  }

  const std::vector<float>& encode = EncodeTable();
  const std::array<float, 256>& decode = DecodeTable();
  // 一格四个像素一起提亮。光只加颜色，窗口背后按 kWindowBehind 折算
  const auto lift = [from = decode.data(), to = encode.data()](uint8_t* o, const F4 (&light)[3], F4 bias) {
    F4 c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    Unpack(o, c[0], c[1], c[2], c[3]);
    const F4 behind = (F4(255.0f) - c[3]) * kWindowBehind;
    for (int i = 0; i < 3; ++i) {
      int32_t was[4];
      Min(c[i] + behind, 255.0f).StoreInt(was);
      const float old[4] = {from[was[0]], from[was[1]], from[was[2]], from[was[3]]};
      const F4 next = Lookup(to, Min(F4::Load(old) + light[i], 1.0f) * 4096.0f);
      c[i] = Min(c[i] + Max(next * 255.0f - F4::FromInt(was), 0.0f) + bias, 255.0f);
    }
    Pack(c[0], c[1], c[2], c[3], o);
  };
  // 一格里每个像素在左右两格之间的位置，除了最边上都一样
  std::array<float, kLow> part{};
  for (int i = 0; i < kLow; ++i) part[static_cast<size_t>(i)] = (kLow + i + 0.5f) / kLow - 0.5f - static_cast<float>(i < kLow / 2 ? 0 : 1);
  const int cell0 = std::max(0, view_.x0 / kLow - lights.x0), cell1 = std::min(w, (view_.x1 + kLow - 1) / kLow - lights.x0);
  Rows(crew_.get(), std::max(view_.y0, lights.y0 * kLow), std::min(view_.y1, lights.y1 * kLow), [&](int first, int last) {
    // 低分辨率的一行，按蓝、绿、红、0 排好，四个一组取用。两头各多放一格，边上不用另外判断
    std::vector<float> line(static_cast<size_t>(w + 2) * 4, 0.0f), covered(static_cast<size_t>(all_w) * kLow);
    std::vector<char> lit(static_cast<size_t>(w));
    bool any = false;
    for (int y = first; y < last; ++y) {
      if (y == first || y % kLow == 0) {  // 同一格里的几行用的是同样三行，只查一次
        const int cy = y / kLow - lights.y0, near0 = std::max(0, cy - 1), near1 = std::min(h - 1, cy + 1);
        lit.assign(static_cast<size_t>(w), char{0});
        for (int ly = near0; ly <= near1; ++ly) {
          const LinearColor* from = &sum[static_cast<size_t>(ly) * w];
          for (int x = 0; x < w; ++x) lit[static_cast<size_t>(x)] = static_cast<char>(lit[static_cast<size_t>(x)] | (from[x].r + from[x].g + from[x].b > kFaint ? 1 : 0));
        }
        any = std::find(lit.begin(), lit.end(), char{1}) != lit.end();
      }
      if (!any) continue;
      {
        const float fy = std::clamp((y + 0.5f) / kLow - 0.5f, 0.0f, static_cast<float>(all_h - 1));
        const int low = static_cast<int>(fy), y0 = std::max(0, low - lights.y0), y1 = std::min(low + 1 - lights.y0, h - 1);
        const float v = fy - low;
        const LinearColor *a = &sum[static_cast<size_t>(y0) * w], *b = &sum[static_cast<size_t>(y1) * w];
        for (int x = 0; x < w; ++x) {
          float* to = &line[static_cast<size_t>(x + 1) * 4];
          to[0] = a[x].b + (b[x].b - a[x].b) * v, to[1] = a[x].g + (b[x].g - a[x].g) * v, to[2] = a[x].r + (b[x].r - a[x].r) * v;
        }
        std::copy_n(&line[4], 4, &line[0]), std::copy_n(&line[static_cast<size_t>(w) * 4], 4, &line[static_cast<size_t>(w + 1) * 4]);
      }
      CoverRow(s, y, covered, true);
      const float* noise = NoiseRow(y + 59);
      for (int cell = cell0; cell < cell1; ++cell) {
        if (!lit[static_cast<size_t>(cell)]) continue;
        const int x0 = (cell + lights.x0) * kLow, n = std::min(s.width, x0 + kLow) - x0;
        touched_.Add(y, x0, x0 + n);
        // 前两个像素在左边那格与这格之间，后两个在这格与右边那格之间
        const float* mid = &line[static_cast<size_t>(cell + 1) * 4];
        const F4 keep = F4(1.0f) - F4(1.0f - kOnSource) * F4::Load(&covered[static_cast<size_t>(x0)]), at = F4::Load(part.data());
        const auto channel = [&](int i) {
          const float from[4] = {mid[i - 4], mid[i - 4], mid[i], mid[i]}, to[4] = {mid[i], mid[i], mid[i + 4], mid[i + 4]};
          return (F4::Load(from) + (F4::Load(to) - F4::Load(from)) * at) * keep;
        };
        const F4 light[3] = {channel(0), channel(1), channel(2)};
        P* o = &out[(static_cast<size_t>(y) * s.width + x0) * kSpan<P>];
        if constexpr (std::is_same_v<P, float>) {
          // 窗口背后的那份先记着，收尾时按还露出多少折算
          float v[3][4];
          for (int i = 0; i < 3; ++i) light[i].Store(v[i]);
          for (int i = 0; i < n; ++i, o += kSpan<P>) {
            if (o[3] > 0.0f) LayLight(o, LinearColor{v[2][i], v[1][i], v[0][i]}, o[3]);
            o[4] = v[0][i], o[5] = v[1][i], o[6] = v[2][i];
          }
        } else {
          const F4 bias = F4::Load(&noise[x0 & (kNoiseSide - 1)]) * 0.4f + 0.5f;
          if (n == kLow) {
            lift(o, light, bias);
          } else {  // 右边不满一格
            uint8_t part4[kLow * 4] = {};
            std::copy_n(o, n * 4, part4);
            lift(part4, light, bias);
            std::copy_n(part4, n * 4, o);
          }
        }
      }
    }
  });
}

template void SceneRenderer::AddBloom(const Scene&, std::vector<uint8_t>&);
template void SceneRenderer::AddBloom(const Scene&, std::vector<float>&);

}  // namespace suzu::render
