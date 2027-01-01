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
  const int w = bright_w_, h = static_cast<int>(bright_.size()) / std::max(1, w);
  if (w <= 0 || h <= 0) return;
  std::vector<LinearColor> sum = Blurred(bright_, w, h, kTight.sigma * s.bloom_unit / kLow);
  const int hw = (w + 1) / 2, hh = (h + 1) / 2;
  std::vector<LinearColor> half(static_cast<size_t>(hw) * hh), wide(half.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) AddScaled(half[static_cast<size_t>(y / 2) * hw + x / 2], bright_[static_cast<size_t>(y) * w + x], 0.25f);
  }
  for (const Scale& at : kWide) {
    const std::vector<LinearColor> b = Blurred(half, hw, hh, at.sigma * s.bloom_unit / (2 * kLow));
    for (size_t i = 0; i < b.size(); ++i) AddScaled(wide[i], b[i], at.weight);
  }
  for (int y = 0; y < h; ++y) {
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
  const float fade = kEdgeFade * s.bloom_unit / kLow;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float edge = std::min({x, y, w - 1 - x, h - 1 - y}) / std::max(1.0f, fade);
      if (edge >= 1.0f) continue;
      LinearColor& c = sum[static_cast<size_t>(y) * w + x];
      const float k = edge * edge * (3.0f - 2.0f * edge);
      c = LinearColor{c.r * k, c.g * k, c.b * k};
    }
  }

  const std::vector<float>& encode = EncodeTable();
  const std::array<float, 256>& decode = DecodeTable();
  const auto lift = [from = decode.data(), to = encode.data()](uint8_t* o, const LinearColor& light, float behind, float bias) {
    const float v[4] = {static_cast<float>(o[0]), static_cast<float>(o[1]), static_cast<float>(o[2]), 0.0f};
    int32_t was[4], at[4];
    Min(F4::Load(v) + behind, 255.0f).StoreInt(was);
    const float old[4] = {from[was[0]], from[was[1]], from[was[2]], 0.0f}, more[4] = {light.b, light.g, light.r, 0.0f};
    (Min(F4::Load(old) + F4::Load(more), 1.0f) * 4096.0f).StoreInt(at);
    const float next[4] = {to[at[0]], to[at[1]], to[at[2]], 0.0f};
    Min(F4::Load(v) + Max(F4::Load(next) * 255.0f - F4::FromInt(was), 0.0f) + bias, 255.0f).StoreInt(at);
    for (int i = 0; i < 3; ++i) o[i] = static_cast<uint8_t>(at[i]);
  };
  LowRow row(sum, w, h);
  std::vector<char> lit(static_cast<size_t>(w));
  std::vector<float> source(static_cast<size_t>(s.width));
  // 一格里每个像素在左右两格之间的位置，除了最边上都一样
  std::array<float, kLow> part{};
  for (int i = 0; i < kLow; ++i) part[static_cast<size_t>(i)] = (kLow + i + 0.5f) / kLow - 0.5f - static_cast<float>(i < kLow / 2 ? 0 : 1);
  for (int y = 0; y < s.height; ++y) {
    const int near0 = std::max(0, y / kLow - 1), near1 = std::min(h - 1, y / kLow + 1);
    std::fill(lit.begin(), lit.end(), char{0});
    bool any = false;
    for (int ly = near0; ly <= near1; ++ly) {
      const LinearColor* from = &sum[static_cast<size_t>(ly) * w];
      for (int x = 0; x < w; ++x) {
        if (from[x].r + from[x].g + from[x].b > kFaint) lit[static_cast<size_t>(x)] = 1, any = true;
      }
    }
    if (!any) continue;
    row.Seek(y);
    CoverRow(s, y, source, true);
    const float* noise = NoiseRow(y + 59);
    for (int cell = 0; cell < w; ++cell) {
      if (!lit[static_cast<size_t>(cell)]) continue;
      for (int x = cell * kLow; x < std::min(s.width, (cell + 1) * kLow); ++x) {
        P* o = &out[(static_cast<size_t>(y) * s.width + x) * kSpan<P>];
        const int i = x - cell * kLow;
        LinearColor c = cell > 0 && cell + 1 < w ? row.Between(i < kLow / 2 ? cell - 1 : cell, part[static_cast<size_t>(i)]) : row.At(x);
        const float keep = 1.0f - (1.0f - kOnSource) * source[static_cast<size_t>(x)];
        c = LinearColor{c.r * keep, c.g * keep, c.b * keep};
        if constexpr (std::is_same_v<P, float>) {
          // 窗口背后的那份先记着，收尾时按还露出多少折算
          if (o[3] > 0.0f) LayLight(o, c, o[3]);
          o[4] = c.b, o[5] = c.g, o[6] = c.r;
          continue;
        } else {
          const float behind = (255 - o[3]) * kWindowBehind, bias = noise[x & (kNoiseSide - 1)] * 0.4f + 0.5f;
          lift(o, c, behind, bias);
        }
      }
    }
  }
}

template void SceneRenderer::AddBloom(const Scene&, std::vector<uint8_t>&);
template void SceneRenderer::AddBloom(const Scene&, std::vector<float>&);

}  // namespace suzu::render
