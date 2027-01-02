#include "texture_map.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "scene_internal.h"

// 只要 PNG 和 JPEG，不碰文件系统
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 4096
#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4100 4127 4244 4456 4457 4505 4996)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

namespace suzu::render {
namespace {

constexpr int kMaxTextureSide = 4096;
constexpr float kMostTaps = 4.0f;

// 缩小一半。颜色在线性光里平均，透明的地方不把它的颜色带进来
TextureMap::Level Half(const TextureMap::Level& from, bool color) {
  const std::array<float, 257>& decode = DecodeSrgbTable();
  const std::vector<float>& encode = EncodeTable();
  TextureMap::Level to{std::max(1, from.w / 2), std::max(1, from.h / 2), {}};
  to.rgba.resize(static_cast<size_t>(to.w) * static_cast<size_t>(to.h) * 4);
  struct Part { int at[3]; float k[3]; };  // 单数的边，每格摊到三格上
  const auto split = [](int n, int m) {
    std::vector<Part> all(static_cast<size_t>(m));
    const double step = static_cast<double>(n) / m;
    for (int i = 0; i < m; ++i) {
      const double a = i * step, b = a + step;
      for (int j = 0; j < 3; ++j) {
        const int cell = static_cast<int>(a) + j;
        all[static_cast<size_t>(i)].at[j] = std::min(cell, n - 1);
        all[static_cast<size_t>(i)].k[j] = static_cast<float>(std::max(0.0, std::min(b, cell + 1.0) - std::max(a, static_cast<double>(cell))) / step);
      }
    }
    return all;
  };
  const std::vector<Part> xs = split(from.w, to.w), ys = split(from.h, to.h);
  for (size_t y = 0; y < ys.size(); ++y) {
    for (size_t x = 0; x < xs.size(); ++x) {
      float sum[4] = {0, 0, 0, 0}, weight = 0.0f;
      for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
          const float k = xs[x].k[i] * ys[y].k[j];
          if (!(k > 0.0f)) continue;
          const uint8_t* p = &from.rgba[(static_cast<size_t>(ys[y].at[j]) * static_cast<size_t>(from.w) + static_cast<size_t>(xs[x].at[i])) * 4];
          const float a = color ? k * static_cast<float>(p[3]) : k;
          for (int c = 0; c < 3; ++c) sum[c] += a * (color ? decode[p[c]] : static_cast<float>(p[c]));
          sum[3] += k * static_cast<float>(p[3]), weight += a;
        }
      }
      uint8_t* o = &to.rgba[(y * xs.size() + x) * 4];
      const float inv = weight > 0.0f ? 1.0f / weight : 0.0f;
      for (int c = 0; c < 3; ++c) {
        const float v = sum[c] * inv;
        o[c] = static_cast<uint8_t>((color ? encode[static_cast<size_t>(Sat(v) * 4096.0f + 0.5f)] * 255.0f : v) + 0.5f);
      }
      o[3] = static_cast<uint8_t>(sum[3] + 0.5f);
    }
  }
  return to;
}

int Wrapped(int i, int n, TextureRef::Wrap how) noexcept {
  if (i >= 0 && i < n) return i;
  if (how == TextureRef::Wrap::kClamp) return i < 0 ? 0 : n - 1;
  if (how == TextureRef::Wrap::kRepeat) {
    i %= n;
    return i < 0 ? i + n : i;
  }
  i %= 2 * n;
  if (i < 0) i += 2 * n;
  return i < n ? i : 2 * n - 1 - i;
}

// 把 u 收到 [0, 1) 附近，铺得再远也不丢精度
float Near(float u, TextureRef::Wrap how) noexcept { return how == TextureRef::Wrap::kClamp ? std::clamp(u, -1.0f, 2.0f) : u - 2.0f * std::floor(u * 0.5f); }

TextureSpot Move(const TextureRef& r, const TextureSpot& s) noexcept {
  TextureSpot o = s;
  if (r.moved) {
    const std::array<float, 6>& m = r.to;
    o.u = m[0] * s.u + m[1] * s.v + m[2], o.v = m[3] * s.u + m[4] * s.v + m[5];
    o.ux = m[0] * s.ux + m[1] * s.vx, o.vx = m[3] * s.ux + m[4] * s.vx;
    o.uy = m[0] * s.uy + m[1] * s.vy, o.vy = m[3] * s.uy + m[4] * s.vy;
  }
  o.u = Near(o.u, r.wrap_u), o.v = Near(o.v, r.wrap_v);
  return o;
}

}  // namespace

bool TextureMap::Halve() {
  if (levels.size() < 2) return false;
  levels.erase(levels.begin());
  return true;
}

std::shared_ptr<TextureMap> DecodeTexture(const uint8_t* data, size_t size, bool color, size_t& pixels, std::string& error) {
  const bool png = size > 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G', jpeg = size > 3 && data[0] == 0xFF && data[1] == 0xD8;
  int w = 0, h = 0, channels = 0;
  const auto side = [data](size_t at) { return (static_cast<uint32_t>(data[at]) << 24) | (static_cast<uint32_t>(data[at + 1]) << 16) | (static_cast<uint32_t>(data[at + 2]) << 8) | data[at + 3]; };
  if (png && size > 24 && std::max(side(16), side(20)) > static_cast<uint32_t>(kMaxTextureSide)) return error = "images are too large", nullptr;
  if ((!png && !jpeg) || size > 0x7fffffffu || stbi_info_from_memory(data, static_cast<int>(size), &w, &h, &channels) == 0 || w < 1 || h < 1) return error = "images must be PNG or JPEG", nullptr;
  const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
  if (w > kMaxTextureSide || h > kMaxTextureSide || count > pixels) return error = "images are too large", nullptr;
  pixels -= count;
  stbi_uc* raw = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &channels, 4);
  if (raw == nullptr || static_cast<size_t>(w) * static_cast<size_t>(h) != count) return std::free(raw), error = "damaged image", nullptr;
  auto out = std::make_shared<TextureMap>();
  out->color = color;
  TextureMap::Level top{w, h, {}};
  try {
    top.rgba.assign(raw, raw + count * 4);
  } catch (...) {
    std::free(raw);
    throw;
  }
  std::free(raw);
  for (size_t i = 3; i < top.rgba.size() && !out->clear; i += 4) out->clear = top.rgba[i] != 255;
  out->levels.push_back(std::move(top));
  while (out->levels.back().w > 1 || out->levels.back().h > 1) out->levels.push_back(Half(out->levels.back(), color));
  const uint8_t* m = out->levels.back().rgba.data();
  for (size_t c = 0; c < 4; ++c) out->mean[c] = color && c < 3 ? DecodeSrgbTable()[m[c]] : static_cast<float>(m[c]) / 255.0f;
  return out;
}

TextureCut::TextureCut(const TextureRef& r, const TextureSpot& spot) noexcept {
  const TextureSpot s = Move(r, spot);
  const std::vector<TextureMap::Level>& levels = r.map->levels;
  const float w = static_cast<float>(levels[0].w), h = static_cast<float>(levels[0].h);
  const float across = std::sqrt(s.ux * s.ux * w * w + s.vx * s.vx * h * h), down = std::sqrt(s.uy * s.uy * w * w + s.vy * s.vy * h * h);
  const bool wide = across >= down;
  const float most = std::max(across, down), least = std::max(1.0f, std::min(across, down));
  const int taps = static_cast<int>(std::clamp(std::ceil(most / least - 0.25f), 1.0f, kMostTaps));
  const float lod = most > 1.0f ? std::max(0.0f, std::log2(std::max(least, most / static_cast<float>(taps)))) : 0.0f;
  const size_t last = levels.size() - 1, a = std::min(last, static_cast<size_t>(std::min(lod, 31.0f)));
  // 只在两份正中间那一段混合，其余取近的一份：看不出差别，少取一半
  const float mix = a == last ? 0.0f : Sat((lod - static_cast<float>(a)) * 2.0f - 0.5f), du = wide ? s.ux : s.uy, dv = wide ? s.vx : s.vy;
  const auto add = [&](size_t level, float u, float v, float share) {
    const TextureMap::Level& l = levels[level];
    const float x = u * static_cast<float>(l.w) - 0.5f, y = v * static_cast<float>(l.h) - 0.5f, fx = std::floor(x), fy = std::floor(y), p = x - fx, q = y - fy;
    const int i = static_cast<int>(fx), j = static_cast<int>(fy);
    const uint32_t x0 = static_cast<uint32_t>(Wrapped(i, l.w, r.wrap_u)), x1 = static_cast<uint32_t>(Wrapped(i + 1, l.w, r.wrap_u));
    const uint32_t y0 = static_cast<uint32_t>(Wrapped(j, l.h, r.wrap_v)) * static_cast<uint32_t>(l.w), y1 = static_cast<uint32_t>(Wrapped(j + 1, l.h, r.wrap_v)) * static_cast<uint32_t>(l.w);
    corners_[count_++] = Corner{{(y0 + x0) * 4, (y0 + x1) * 4, (y1 + x0) * 4, (y1 + x1) * 4}, {(1 - p) * (1 - q) * share, p * (1 - q) * share, (1 - p) * q * share, p * q * share}, static_cast<uint8_t>(level)};
  };
  const float share = 1.0f / static_cast<float>(taps);
  for (int i = 0; i < taps; ++i) {
    const float t = (static_cast<float>(i) + 0.5f) * share - 0.5f, u = s.u + du * t, v = s.v + dv * t;
    if (mix < 1.0f) add(a, u, v, share * (1.0f - mix));
    if (mix > 0.0f) add(a + 1, u, v, share * mix);
  }
}

F4 TextureCut::Take(const TextureMap& m) const noexcept {
  const float* table = DecodeSrgbTable().data();
  float sum[4] = {0, 0, 0, 0};
  if (m.clear) {  // 有透明时按露出来的部分平均
    for (size_t n = 0; n < count_; ++n) {
      const uint8_t* from = m.levels[corners_[n].level].rgba.data();
      for (size_t i = 0; i < 4; ++i) {
        const uint8_t* t = from + corners_[n].at[i];
        const float k = corners_[n].k[i] * static_cast<float>(t[3]);
        for (int c = 0; c < 3; ++c) sum[c] += k * (m.color ? table[t[c]] : static_cast<float>(t[c]) * (1.0f / 255.0f));
        sum[3] += k;
      }
    }
    const float inv = sum[3] > 1e-3f ? 1.0f / sum[3] : 0.0f;
    const float out[4] = {sum[0] * inv, sum[1] * inv, sum[2] * inv, sum[3] * (1.0f / 255.0f)};
    return F4::Load(out);
  }
  for (size_t n = 0; n < count_; ++n) {
    const uint8_t* from = m.levels[corners_[n].level].rgba.data();
    for (size_t i = 0; i < 4; ++i) {
      const uint8_t* t = from + corners_[n].at[i];
      const float k = corners_[n].k[i];
      if (m.color) sum[0] += k * table[t[0]], sum[1] += k * table[t[1]], sum[2] += k * table[t[2]];
      else sum[0] += k * static_cast<float>(t[0]), sum[1] += k * static_cast<float>(t[1]), sum[2] += k * static_cast<float>(t[2]);
    }
  }
  const float unit = m.color ? 1.0f : 1.0f / 255.0f;
  const float out[4] = {sum[0] * unit, sum[1] * unit, sum[2] * unit, 1.0f};
  return F4::Load(out);
}

float TextureRef::Alpha(const TextureSpot& spot) const noexcept {
  if (!map->clear) return 1.0f;
  const TextureSpot s = Move(*this, spot);
  const float w = static_cast<float>(map->levels[0].w), h = static_cast<float>(map->levels[0].h);
  const float size = std::max({1.0f, std::min(std::hypot(s.ux * w, s.vx * h), std::hypot(s.uy * w, s.vy * h))});
  const TextureMap::Level& l = map->levels[std::min(map->levels.size() - 1, static_cast<size_t>(std::min(31.0f, std::log2(size))))];
  const float x = s.u * static_cast<float>(l.w) - 0.5f, y = s.v * static_cast<float>(l.h) - 0.5f, fx = std::floor(x), fy = std::floor(y), p = x - fx, q = y - fy;
  const auto at = [&](int i, int j) {
    return static_cast<float>(l.rgba[(static_cast<size_t>(Wrapped(static_cast<int>(fy) + j, l.h, wrap_v)) * static_cast<size_t>(l.w) + static_cast<size_t>(Wrapped(static_cast<int>(fx) + i, l.w, wrap_u))) * 4 + 3]);
  };
  return ((at(0, 0) * (1 - p) + at(1, 0) * p) * (1 - q) + (at(0, 1) * (1 - p) + at(1, 1) * p) * q) / 255.0f;
}

}  // namespace suzu::render
