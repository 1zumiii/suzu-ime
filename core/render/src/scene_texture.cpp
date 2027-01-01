#include "scene_texture.h"

#include <array>

#include "scene_linear.h"

namespace suzu::render {
namespace {

bool HasFrontMesh(const SceneElement& e) noexcept {
  const SurfaceMaterial& m = e.material;
  return m.texture_front && m.texture != SurfaceTexture::kDots && m.dot_spacing >= 2.0f && m.dot_strength > 0.0f;
}

}  // namespace

template <class P>
void DrawFrontMesh(const Scene& s, std::vector<P>& out) {
  if (std::none_of(s.elements.begin(), s.elements.end(), HasFrontMesh)) return;
  // 每个像素盖住多少，和按盖住多少算的颜色（蓝、绿、红）。没有颜色的网是黑的，只遮光
  std::array<std::vector<float>, 3> tint;
  const bool tinted = std::any_of(s.elements.begin(), s.elements.end(), [](const SceneElement& e) { return HasFrontMesh(e) && e.material.dot_tint; });
  if (tinted) for (std::vector<float>& t : tint) t.assign(static_cast<size_t>(s.width) * static_cast<size_t>(s.height), 0.0f);
  std::vector<float> veil(static_cast<size_t>(s.width) * static_cast<size_t>(s.height), 0.0f);
  // 按前后顺序，上面的部件换掉下面的网，渐隐的按比例换
  for (const SceneElement& e : s.elements) {
    const SurfaceMaterial& m = e.material;
    const bool mesh = HasFrontMesh(e);
    const float mid_x = (e.rect.left + e.rect.right) * 0.5f, mid_y = (e.rect.top + e.rect.bottom) * 0.5f;
    const float depth = std::min(1.0f, m.dot_radius * 2.0f) * m.dot_strength;
    const int x0 = std::max(0, static_cast<int>(e.rect.left) - 1), x1 = std::min(s.width, static_cast<int>(e.rect.right) + 2);
    const int y0 = std::max(0, static_cast<int>(e.rect.top) - 1), y1 = std::min(s.height, static_cast<int>(e.rect.bottom) + 2);
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
        const float inside = std::clamp(0.5f - ShapeDistance(e, px, py), 0.0f, 1.0f) * e.presence;
        if (inside <= 0.0f) continue;
        const float line = mesh ? std::clamp(m.dot_radius + 0.5f - MeshDistance(m.texture, px - mid_x, py - mid_y, m.dot_spacing), 0.0f, 1.0f) * depth : 0.0f;
        const size_t p = static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x);
        veil[p] += (line - veil[p]) * inside;
        if (!tinted) continue;
        const float own[3] = {static_cast<float>(m.dot_color.b), static_cast<float>(m.dot_color.g), static_cast<float>(m.dot_color.r)};
        for (size_t c = 0; c < 3; ++c) tint[c][p] += ((m.dot_tint ? own[c] * line : 0.0f) - tint[c][p]) * inside;
      }
    }
  }
  for (size_t p = 0; p < veil.size(); ++p) {
    if (veil[p] <= 0.0f) continue;
    if constexpr (std::is_same_v<P, float>) {
      float* o = &out[p * kSpan<P>];
      const float alpha = o[3], keep = 1.0f - veil[p], dim = ShadeLinear(keep);
      for (size_t c = 0; c < 3; ++c) o[c] = !tinted ? o[c] * dim : alpha > 0.0f ? alpha * Decode(Encode(o[c] / alpha) * keep + tint[c][p] / 255.0f) : 0.0f;
      for (size_t c = 4; c < 7; ++c) o[c] *= dim;
      continue;
    }
    const float solid = static_cast<float>(out[p * 4 + 3]) / 255.0f;
    for (size_t c = 0; c < 3; ++c) {
      out[p * 4 + c] = static_cast<uint8_t>(static_cast<float>(out[p * 4 + c]) * (1.0f - veil[p]) + (tinted ? tint[c][p] * solid : 0.0f) + 0.5f);
    }
  }
}

template void DrawFrontMesh(const Scene&, std::vector<uint8_t>&);
template void DrawFrontMesh(const Scene&, std::vector<float>&);

}  // namespace suzu::render
