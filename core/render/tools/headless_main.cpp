// Headless 离屏渲染与像素回归工具（零平台依赖，直接输出标准 PNG 并支持与参考图逐像素比对）。
// 用法：suzu_render_headless --out <file.png> [--dpi 1.25] [--vertical] [--template pill] [--theme <theme.json>] [--time 0] [--diff <ref.png>] [--max-diff 0]

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/image_ops.h"
#include "suzu/render/scene_theme.h"

namespace {

using namespace suzu::render;

// ---- 零依赖标准 PNG 读写（支持写出无压缩 zlib store PNG 与读回同格式参考 PNG 做回归比对） ----

uint32_t Crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) {
      crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

uint32_t ReadBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

void AppendBE32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void AppendChunk(std::vector<uint8_t>& png, const char type[4], const std::vector<uint8_t>& data) {
  AppendBE32(png, static_cast<uint32_t>(data.size()));
  const size_t start = png.size();
  png.insert(png.end(), type, type + 4);
  png.insert(png.end(), data.begin(), data.end());
  AppendBE32(png, Crc32(png.data() + start, png.size() - start));
}

bool WritePngRgba(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba) {
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(h) * (1 + w * 4));
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    const uint8_t* row = rgba.data() + static_cast<size_t>(y) * w * 4;
    raw.insert(raw.end(), row, row + static_cast<size_t>(w) * 4);
  }

  std::vector<uint8_t> z;
  z.push_back(0x78);
  z.push_back(0x01);
  uint32_t s1 = 1, s2 = 0;
  for (uint8_t b : raw) {
    s1 = (s1 + b) % 65521u;
    s2 = (s2 + s1) % 65521u;
  }
  size_t off = 0;
  while (off < raw.size()) {
    const size_t chunk = std::min<size_t>(65535, raw.size() - off);
    const bool final_block = (off + chunk == raw.size());
    z.push_back(final_block ? 0x01 : 0x00);
    const uint16_t len16 = static_cast<uint16_t>(chunk);
    const uint16_t nlen16 = static_cast<uint16_t>(~len16);
    z.push_back(static_cast<uint8_t>(len16 & 0xFF));
    z.push_back(static_cast<uint8_t>(len16 >> 8));
    z.push_back(static_cast<uint8_t>(nlen16 & 0xFF));
    z.push_back(static_cast<uint8_t>(nlen16 >> 8));
    z.insert(z.end(), raw.begin() + static_cast<ptrdiff_t>(off),
             raw.begin() + static_cast<ptrdiff_t>(off + chunk));
    off += chunk;
  }
  AppendBE32(z, (s2 << 16) | s1);

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::vector<uint8_t> ihdr;
  AppendBE32(ihdr, static_cast<uint32_t>(w));
  AppendBE32(ihdr, static_cast<uint32_t>(h));
  ihdr.push_back(8);
  ihdr.push_back(6);
  ihdr.push_back(0);
  ihdr.push_back(0);
  ihdr.push_back(0);
  AppendChunk(png, "IHDR", ihdr);
  AppendChunk(png, "IDAT", z);
  AppendChunk(png, "IEND", {});

  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return f.good();
}

bool ReadStoredPngRgba(const std::string& path, int& out_w, int& out_h, std::vector<uint8_t>& out_rgba) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (buf.size() < 33) return false;
  size_t pos = 8;
  std::vector<uint8_t> idat;
  out_w = out_h = 0;
  while (pos + 12 <= buf.size()) {
    const uint32_t len = ReadBE32(buf.data() + pos);
    if (pos + 12 + len > buf.size()) return false;
    const char* type = reinterpret_cast<const char*>(buf.data() + pos + 4);
    const uint8_t* data = buf.data() + pos + 8;
    if (std::string_view(type, 4) == "IHDR" && len == 13) {
      out_w = static_cast<int>(ReadBE32(data));
      out_h = static_cast<int>(ReadBE32(data + 4));
    } else if (std::string_view(type, 4) == "IDAT") {
      idat.insert(idat.end(), data, data + len);
    }
    pos += 12 + len;
  }
  if (out_w <= 0 || out_h <= 0 || idat.size() < 6) return false;
  std::vector<uint8_t> raw;
  size_t zp = 2;
  while (zp + 5 <= idat.size() - 4) {
    const uint8_t hdr = idat[zp];
    if ((hdr & 0x06) != 0) return false;  // 仅支持 store 块参考图
    const uint16_t len = static_cast<uint16_t>(idat[zp + 1] | (idat[zp + 2] << 8));
    zp += 5;
    if (zp + len > idat.size() - 4) return false;
    raw.insert(raw.end(), idat.begin() + static_cast<ptrdiff_t>(zp),
               idat.begin() + static_cast<ptrdiff_t>(zp + len));
    zp += len;
    if (hdr & 0x01) break;
  }
  const size_t stride = 1 + static_cast<size_t>(out_w) * 4;
  if (raw.size() != stride * static_cast<size_t>(out_h)) return false;
  out_rgba.resize(static_cast<size_t>(out_w) * out_h * 4);
  for (int y = 0; y < out_h; ++y) {
    if (raw[static_cast<size_t>(y) * stride] != 0) return false;
    const uint8_t* src = raw.data() + static_cast<size_t>(y) * stride + 1;
    std::copy(src, src + static_cast<size_t>(out_w) * 4,
              out_rgba.data() + static_cast<size_t>(y) * out_w * 4);
  }
  return true;
}

// ---- 轻量 Headless 软件光栅器 ----

struct Canvas {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  bool has_clip = false;
  RectF clip_rect{};
  float clip_radius = 0.0f;

  Canvas(int width, int height) : w(width), h(height), rgba(static_cast<size_t>(width) * height * 4, 0) {}

  float SdfRoundedRect(float px, float py, const RectF& r, float rad) const {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float hw = r.Width() * 0.5f;
    const float hh = r.Height() * 0.5f;
    const float cr = std::clamp(rad, 0.0f, std::min(hw, hh));
    const float qx = std::fabs(px - cx) - (hw - cr);
    const float qy = std::fabs(py - cy) - (hh - cr);
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - cr;
  }

  void BlendPixel(int x, int y, Rgba src, float cov) {
    if (x < 0 || y < 0 || x >= w || y >= h || cov <= 0.0f) return;
    if (has_clip) {
      const float cd = SdfRoundedRect(x + 0.5f, y + 0.5f, clip_rect, clip_radius);
      cov *= std::clamp(0.5f - cd, 0.0f, 1.0f);
      if (cov <= 0.0f) return;
    }
    const float sa = (static_cast<float>(src.a) / 255.0f) * std::clamp(cov, 0.0f, 1.0f);
    if (sa <= 1e-4f) return;
    const size_t p = (static_cast<size_t>(y) * w + x) * 4;
    const float da = static_cast<float>(rgba[p + 3]) / 255.0f;
    const float oa = sa + da * (1.0f - sa);
    if (oa <= 1e-4f) return;
    auto mix = [&](uint8_t sc, uint8_t dc) -> uint8_t {
      const float v = (sc * sa + dc * da * (1.0f - sa)) / oa;
      return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    };
    rgba[p + 0] = mix(src.r, rgba[p + 0]);
    rgba[p + 1] = mix(src.g, rgba[p + 1]);
    rgba[p + 2] = mix(src.b, rgba[p + 2]);
    rgba[p + 3] = static_cast<uint8_t>(std::lround(std::clamp(oa * 255.0f, 0.0f, 255.0f)));
  }

  static float HashNoise(int x, int y) noexcept {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return static_cast<float>(h & 0xFFFFu) / 65535.0f - 0.5f;  // [-0.5, 0.5]
  }

  static Rgba LerpRgba(Rgba a, Rgba b, float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    auto mix = [t](uint8_t u, uint8_t v) -> uint8_t {
      return static_cast<uint8_t>(std::lround(u + (v - u) * t));
    };
    return Rgba{mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
  }

  void FillRoundedRect(const RectF& r, float rad, Rgba color, float opacity,
                       const MaterialSpec* mat = nullptr) {
    const int x0 = std::max(0, static_cast<int>(std::floor(r.left - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(r.top - 1.0f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(r.right + 1.0f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(r.bottom + 1.0f)));
    const float rw = std::max(1.0f, r.Width());
    const float rh = std::max(1.0f, r.Height());
    const float rad_ang = (mat ? mat->angle_deg : 0.0f) * 3.14159265f / 180.0f;
    const float dir_x = std::cos(rad_ang);
    const float dir_y = std::sin(rad_ang);
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const float d = SdfRoundedRect(x + 0.5f, y + 0.5f, r, rad);
        const float cov = std::clamp(0.5f - d, 0.0f, 1.0f) * opacity;
        if (cov <= 0.0f) continue;
        Rgba sample = color;
        if (mat != nullptr) {
          if (mat->kind == MaterialKind::kLinearGradient) {
            const float u = (x + 0.5f - r.left) / rw - 0.5f;
            const float v = (y + 0.5f - r.top) / rh - 0.5f;
            const float t = std::clamp(u * dir_x + v * dir_y + 0.5f, 0.0f, 1.0f);
            sample = LerpRgba(mat->primary_color, mat->secondary_color, t);
          } else if (mat->kind == MaterialKind::kNoisePaper) {
            const float n = HashNoise(x, y) * 28.0f * std::clamp(mat->noise_strength, 0.0f, 1.0f);
            auto add = [n](uint8_t c) -> uint8_t {
              return static_cast<uint8_t>(std::clamp(std::lround(c + n), 0L, 255L));
            };
            sample = Rgba{add(mat->primary_color.r), add(mat->primary_color.g),
                          add(mat->primary_color.b), mat->primary_color.a};
          } else if (mat->kind == MaterialKind::kBackdropBlur) {
            const float frost = HashNoise(x / 2, y / 2) * 10.0f;
            auto add = [frost](uint8_t c) -> uint8_t {
              return static_cast<uint8_t>(std::clamp(std::lround(c + frost), 0L, 255L));
            };
            const uint8_t a = static_cast<uint8_t>(
                std::clamp(std::lround(mat->primary_color.a * mat->tint_opacity), 0L, 255L));
            sample = Rgba{add(mat->primary_color.r), add(mat->primary_color.g),
                          add(mat->primary_color.b), a};
          }
        }
        BlendPixel(x, y, sample, cov);
      }
    }
  }

  void ApplyPostProcess(const PostProcessPass& pass, int panel_x, int panel_y,
                        int panel_w, int panel_h) {
    if (!pass.enabled || pass.intensity <= 0.0f) return;
    if (pass.kind == PostProcessKind::kPaperGrain) {
      const float amp = 24.0f * std::clamp(pass.intensity, 0.0f, 1.0f);
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          const size_t p = (static_cast<size_t>(y) * w + x) * 4;
          if (rgba[p + 3] < 16) continue;
          const float n = HashNoise(x + 17, y + 31) * amp;
          for (int c = 0; c < 3; ++c) {
            rgba[p + c] = static_cast<uint8_t>(
                std::clamp(std::lround(rgba[p + c] + n), 0L, 255L));
          }
        }
      }
    } else if (pass.kind == PostProcessKind::kVignette) {
      const float cx = panel_x + panel_w * 0.5f;
      const float cy = panel_y + panel_h * 0.5f;
      const float max_r = std::max(1.0f, std::hypot(panel_w * 0.5f, panel_h * 0.5f));
      const float strength = std::clamp(pass.intensity, 0.0f, 0.8f);
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          const size_t p = (static_cast<size_t>(y) * w + x) * 4;
          if (rgba[p + 3] < 16) continue;
          const float dist = std::hypot(x + 0.5f - cx, y + 0.5f - cy) / max_r;
          const float factor = 1.0f - strength * std::clamp(dist * dist, 0.0f, 1.0f);
          for (int c = 0; c < 3; ++c) {
            rgba[p + c] = static_cast<uint8_t>(
                std::clamp(std::lround(rgba[p + c] * factor), 0L, 255L));
          }
        }
      }
    } else if (pass.kind == PostProcessKind::kBloom) {
      const float thresh = std::clamp(pass.threshold > 0.0f ? pass.threshold : 0.75f, 0.0f, 1.0f);
      const float gain = std::clamp(pass.intensity, 0.0f, 1.0f) * 0.35f;
      std::vector<uint8_t> bright(static_cast<size_t>(w) * h * 4, 0);
      for (size_t p = 0; p < bright.size(); p += 4) {
        if (rgba[p + 3] < 16) continue;
        const float luma = (0.2126f * rgba[p] + 0.7152f * rgba[p + 1] + 0.0722f * rgba[p + 2]) / 255.0f;
        if (luma > thresh) {
          bright[p + 0] = rgba[p + 0];
          bright[p + 1] = rgba[p + 1];
          bright[p + 2] = rgba[p + 2];
          bright[p + 3] = rgba[p + 3];
        }
      }
      // 3x3 柔光扩散叠加
      for (int y = 1; y + 1 < h; ++y) {
        for (int x = 1; x + 1 < w; ++x) {
          const size_t p = (static_cast<size_t>(y) * w + x) * 4;
          if (rgba[p + 3] < 16) continue;
          float sum[3] = {0, 0, 0};
          for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
              const size_t q = (static_cast<size_t>(y + dy) * w + (x + dx)) * 4;
              for (int c = 0; c < 3; ++c) sum[c] += bright[q + c];
            }
          }
          for (int c = 0; c < 3; ++c) {
            const float v = rgba[p + c] + (sum[c] / 9.0f) * gain;
            rgba[p + c] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
          }
        }
      }
    }
  }

  void StrokeRoundedRect(const RectF& r, float rad, float width, Rgba color, float opacity) {
    const float hw = width * 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(r.left - hw - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(r.top - hw - 1.0f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(r.right + hw + 1.0f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(r.bottom + hw + 1.0f)));
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const float d = std::fabs(SdfRoundedRect(x + 0.5f, y + 0.5f, r, rad)) - hw;
        BlendPixel(x, y, color, std::clamp(0.5f - d, 0.0f, 1.0f) * opacity);
      }
    }
  }

  void DrawShadow(const RectF& r, float rad, float sigma, Rgba color, float opacity) {
    int pad = 0;
    const int sw = std::max(1, static_cast<int>(std::lround(r.Width())));
    const int sh = std::max(1, static_cast<int>(std::lround(r.Height())));
    auto mask = BlurredRoundedRectMask(sw, sh, rad, sigma, pad);
    const int mw = sw + 2 * pad;
    const int mh = sh + 2 * pad;
    const int ox = static_cast<int>(std::lround(r.left)) - pad;
    const int oy = static_cast<int>(std::lround(r.top)) - pad;
    for (int y = 0; y < mh; ++y) {
      for (int x = 0; x < mw; ++x) {
        const float m = static_cast<float>(mask[static_cast<size_t>(y) * mw + x]) / 255.0f;
        if (m > 0.0f) BlendPixel(ox + x, oy + y, color, m * opacity);
      }
    }
  }

  void DrawDiamondMarker(const RectF& r, Rgba color, float opacity) {
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float rad = std::min(r.Width(), r.Height()) * 0.45f;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - rad - 1)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - rad - 1)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(cx + rad + 1)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(cy + rad + 1)));
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const float d = std::fabs(x + 0.5f - cx) + std::fabs(y + 0.5f - cy) - rad;
        BlendPixel(x, y, color, std::clamp(0.5f - d, 0.0f, 1.0f) * opacity);
      }
    }
  }

  void DrawPbgra(const RectF& r, const std::vector<uint8_t>& pbgra, int bw, int bh, float opacity) {
    const int ox = static_cast<int>(std::lround(r.left));
    const int oy = static_cast<int>(std::lround(r.top));
    for (int y = 0; y < bh; ++y) {
      for (int x = 0; x < bw; ++x) {
        const size_t p = (static_cast<size_t>(y) * bw + x) * 4;
        const uint8_t a = pbgra[p + 3];
        if (a == 0) continue;
        const uint8_t b = static_cast<uint8_t>(std::min(255, (static_cast<int>(pbgra[p + 0]) * 255 + a / 2) / a));
        const uint8_t g = static_cast<uint8_t>(std::min(255, (static_cast<int>(pbgra[p + 1]) * 255 + a / 2) / a));
        const uint8_t red = static_cast<uint8_t>(std::min(255, (static_cast<int>(pbgra[p + 2]) * 255 + a / 2) / a));
        BlendPixel(ox + x, oy + y, Rgba{red, g, b, a}, opacity);
      }
    }
  }
};

std::vector<uint8_t> MakeSyntheticWidgetPbgra(int w, int h) {
  std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
  const float cx = w * 0.5f, cy = h * 0.5f, rad = std::min(w, h) * 0.44f;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
      const float d = std::sqrt(dx * dx + dy * dy);
      const float a = std::clamp(rad - d + 0.5f, 0.0f, 1.0f);
      if (a <= 0.0f) continue;
      const bool ring = std::fabs(d - rad * 0.86f) < 3.0f;
      const bool eye_l = std::hypot(dx + rad * 0.28f, dy - rad * 0.05f) < rad * 0.14f;
      const bool eye_r = std::hypot(dx - rad * 0.28f, dy - rad * 0.05f) < rad * 0.14f;
      uint8_t r = ring ? 115 : 232;
      uint8_t g = ring ? 98 : 220;
      uint8_t b = ring ? 168 : 248;
      if (eye_l || eye_r) { r = 92; g = 74; b = 138; }
      const size_t p = (static_cast<size_t>(y) * w + x) * 4;
      px[p + 0] = static_cast<uint8_t>(std::lround(b * a));
      px[p + 1] = static_cast<uint8_t>(std::lround(g * a));
      px[p + 2] = static_cast<uint8_t>(std::lround(r * a));
      px[p + 3] = static_cast<uint8_t>(std::lround(a * 255.0f));
    }
  }
  return px;
}

std::vector<uint8_t> MakeSyntheticBgPbgra(int w, int h, bool dark) {
  std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
  for (int y = 0; y < h; ++y) {
    const float ty = static_cast<float>(y) / std::max(1, h - 1);
    for (int x = 0; x < w; ++x) {
      const float tx = static_cast<float>(x) / std::max(1, w - 1);
      const uint8_t r = static_cast<uint8_t>(dark ? (28 + 24 * tx) : (236 + 14 * tx));
      const uint8_t g = static_cast<uint8_t>(dark ? (32 + 20 * ty) : (228 + 18 * ty));
      const uint8_t b = static_cast<uint8_t>(dark ? (48 + 36 * (1.0f - tx)) : (246 - 16 * ty));
      const size_t p = (static_cast<size_t>(y) * w + x) * 4;
      px[p + 0] = b;
      px[p + 1] = g;
      px[p + 2] = r;
      px[p + 3] = 255;
    }
  }
  return px;
}

std::vector<uint8_t> MakeSyntheticFramePbgra(int w, int h, bool corner, bool dark) {
  std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const bool border = (x == 0 || y == 0 || x == w - 1 || y == h - 1);
      const bool dot = corner && ((x + y) % 3 == 0);
      const uint8_t a = (border || dot) ? 230 : 120;
      const uint8_t r = dark ? (corner ? 172 : 128) : (corner ? 148 : 186);
      const uint8_t g = dark ? (corner ? 142 : 112) : (corner ? 116 : 162);
      const uint8_t b = dark ? (corner ? 214 : 178) : (corner ? 182 : 204);
      const size_t p = (static_cast<size_t>(y) * w + x) * 4;
      px[p + 0] = static_cast<uint8_t>((b * a + 127) / 255);
      px[p + 1] = static_cast<uint8_t>((g * a + 127) / 255);
      px[p + 2] = static_cast<uint8_t>((r * a + 127) / 255);
      px[p + 3] = a;
    }
  }
  return px;
}

}  // namespace

int main(int argc, char** argv) {
  std::string out_path = "suzu_headless.png";
  std::string diff_ref;
  std::string preset;
  std::string theme_path;
  double elapsed_s = 0.0;
  int max_diff_allowed = 0;
  float dpi_scale = 1.25f;
  bool vertical = false;
  bool pill = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--out" && i + 1 < argc) out_path = argv[++i];
    else if (arg == "--diff" && i + 1 < argc) diff_ref = argv[++i];
    else if (arg == "--preset" && i + 1 < argc) preset = argv[++i];
    else if (arg == "--theme" && i + 1 < argc) theme_path = argv[++i];
    else if (arg == "--time" && i + 1 < argc) elapsed_s = std::strtod(argv[++i], nullptr);
    else if (arg == "--max-diff" && i + 1 < argc) max_diff_allowed = std::atoi(argv[++i]);
    else if (arg == "--dpi" && i + 1 < argc) dpi_scale = std::strtof(argv[++i], nullptr);
    else if (arg == "--vertical") vertical = true;
    else if (arg == "--template" && i + 1 < argc) pill = (std::string(argv[++i]) == "pill");
  }

  CandidateSnapshot snap;
  snap.preedit = "shu ru fa";
  snap.ai_badge = "AI";
  snap.highlighted = 0;
  snap.page_no = 0;
  snap.is_last_page = false;
  snap.candidates = {
      {"1", "shurufa", "ai \xE2\x9D\x96\xE2\x97\x87"},
      {"2", "shuru", "\xE2\x97\x87\xEF\xB8\x8E"},
      {"3", "sulu", ""},
      {"4", "shulu", ""},
  };

  Appearance ap;
  ap.orientation = vertical ? LayoutOrientation::kVertical : LayoutOrientation::kHorizontal;
  ap.show_preedit = !pill || vertical;
  ap.widget_asset_id = 1;
  ap.widget_img_w = 256;
  ap.widget_img_h = 256;
  ap.widget_height = 48.0f;

  RenderPipelineConfig pipe;
  if (pill) pipe.render_template.kind = RenderTemplateKind::kFloatingPill;

  bool dark_preset = false;
  bool emoji_preset = false;
  if (preset == "classic_light_h") {
    dpi_scale = 1.25f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = true;
  } else if (preset == "classic_dark_v") {
    dark_preset = true;
    dpi_scale = 1.5f;
    ap.orientation = LayoutOrientation::kVertical;
    ap.show_preedit = true;
    ap.vertical_pager_inline = true;
    ap.palette.bg = Rgba{32, 34, 42, 255};
    ap.palette.border = Rgba{64, 68, 82, 255};
    ap.palette.text = Rgba{236, 238, 244, 255};
    ap.palette.preedit = Rgba{198, 206, 224, 255};
    ap.palette.label = Rgba{142, 168, 224, 255};
    ap.palette.comment = Rgba{152, 160, 178, 255};
    ap.palette.hl_bg = Rgba{76, 114, 198, 255};
    ap.palette.hl_fg = Rgba{255, 255, 255, 255};
    ap.palette.marker = Rgba{158, 184, 238, 255};
    ap.shadow_mode = ShadowMode::kCustom;
    ap.shadow = ShadowStyle{10.0f, 1.0f, 0.0f, 4.0f, Rgba{0, 0, 0, 96}};
  } else if (preset == "skin_full_decor") {
    dpi_scale = 2.0f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = true;
    ap.decorations_enabled = true;
    ap.background_asset_id = 10;
    ap.background_img_w = 160;
    ap.background_img_h = 64;
    ap.background_fit = SkinFit::kHeight;
    ap.background_repeat = true;
    ap.background_mask_color = Rgba{255, 255, 255, 42};
    ap.frame_parts[static_cast<size_t>(FramePiece::kTopLeft)] = FramePart{20, 12, 12, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.frame_parts[static_cast<size_t>(FramePiece::kTop)] = FramePart{21, 24, 8, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.frame_parts[static_cast<size_t>(FramePiece::kTopRight)] = FramePart{22, 12, 12, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.frame_parts[static_cast<size_t>(FramePiece::kBottomLeft)] = FramePart{25, 12, 12, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.frame_parts[static_cast<size_t>(FramePiece::kBottom)] = FramePart{26, 24, 8, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.frame_parts[static_cast<size_t>(FramePiece::kBottomRight)] = FramePart{27, 12, 12, 1.0f, 0, 0, FrameEdge::kTile, false};
    ap.widget_asset_id = 1;
    ap.widget_height = 44.0f;
    ap.shadow_mode = ShadowMode::kCustom;
    ap.shadow = ShadowStyle{8.0f, 0.0f, 0.0f, 3.0f, Rgba{40, 32, 64, 72}};
  } else if (preset == "pill_light_h") {
    dpi_scale = 1.25f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = false;
    ap.widget_asset_id = 0;
    pipe.render_template.kind = RenderTemplateKind::kFloatingPill;
  } else if (preset == "mac_scroll_h") {
    // Mac 的排版：小数坐标，放不下时整行滚动，翻页格固定在右边
    dpi_scale = 2.0f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = false;
    ap.widget_asset_id = 0;
    ap.subpixel = ap.overflow_scroll = true;
    ap.max_width = 190.0f;
    ap.scroll_x = 50.0f;
    ap.pager_cell_width = 12.0f;
    snap.highlighted = 1;
  } else if (preset == "emoji_baseline_h") {
    emoji_preset = true;
    dpi_scale = 1.0f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = false;
    ap.item_height = 24.0f;
    ap.widget_asset_id = 0;
    snap.candidates = {
        {"1", "Plain", ""},
        {"2", "Emoji\xF0\x9F\x98\x80", "\xE2\x97\x87"},
        {"3", "Next", ""},
    };
  } else if (preset == "card_grid_gradient") {
    dpi_scale = 1.25f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = false;
    ap.widget_asset_id = 0;
    pipe.render_template.kind = RenderTemplateKind::kCardGrid;
    MaterialSpec panel_mat{};
    panel_mat.id = 1;
    panel_mat.kind = MaterialKind::kLinearGradient;
    panel_mat.primary_color = Rgba{252, 246, 238, 255};
    panel_mat.secondary_color = Rgba{236, 240, 252, 255};
    panel_mat.angle_deg = 25.0f;
    MaterialSpec hl_mat{};
    hl_mat.id = 2;
    hl_mat.kind = MaterialKind::kLinearGradient;
    hl_mat.primary_color = Rgba{92, 133, 214, 255};
    hl_mat.secondary_color = Rgba{132, 108, 224, 255};
    hl_mat.angle_deg = 0.0f;
    pipe.materials = {panel_mat, hl_mat};
    PostProcessPass grain{};
    grain.kind = PostProcessKind::kPaperGrain;
    grain.intensity = 0.35f;
    PostProcessPass vig{};
    vig.kind = PostProcessKind::kVignette;
    vig.intensity = 0.12f;
    pipe.post_passes = {grain, vig};
  } else if (preset == "minimal_inline") {
    dpi_scale = 1.25f;
    ap.orientation = LayoutOrientation::kHorizontal;
    ap.show_preedit = false;
    ap.widget_asset_id = 0;
    pipe.render_template.kind = RenderTemplateKind::kMinimalInline;
  }

  SceneTheme theme;
  if (!theme_path.empty()) {
    const size_t slash = theme_path.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? "" : theme_path.substr(0, slash + 1);
    auto read = [](const std::string& path, std::vector<uint8_t>& bytes) {
      std::ifstream f(path, std::ios::binary);
      if (!f) return false;
      bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      return true;
    };
    std::vector<uint8_t> text;
    std::string error = "cannot read file";
    if (!read(theme_path, text) ||
        !LoadSceneTheme({reinterpret_cast<const char*>(text.data()), text.size()},
                        [&](const std::string& name, std::vector<uint8_t>& b) { return read(dir + name, b); },
                        theme, error)) {
      std::cerr << "Theme " << theme_path << ": " << error << "\n";
      return 3;
    }
    theme.ApplyTextColors(ap.palette);
    theme.ApplyLayout(ap);
    if (theme.has_layout_template) pipe.render_template.kind = theme.layout_template;
    ap.widget_asset_id = 0;
    ap.shadow_mode = ShadowMode::kNone;  // 投影由场景灯光决定
  }

  RenderSession session;
  TextMeasurer measurer = [emoji_preset](std::string_view s, TextRole role, float px, int) {
    if (emoji_preset && role == TextRole::kCandidate && s.find("\xF0\x9F") != std::string_view::npos) {
      return TextMetrics{56.0f, px * 1.6f, px * 1.25f};
    }
    return TextMetrics{static_cast<float>(s.size()) * px * 0.52f, px * 1.25f, px * 0.9f};
  };
  const DisplayList& dl = session.Build(snap, ap, dpi_scale, measurer, &pipe);

  SceneFrame frame;
  std::vector<uint8_t> lit;
  if (!theme_path.empty()) {
    SceneRenderer renderer;
    if (!BuildScene(dl, theme, dpi_scale, elapsed_s, frame) || !renderer.Render(frame.scene, lit)) {
      std::cerr << "Scene render failed\n";
      return 3;
    }
  }

  Canvas canvas(lit.empty() ? dl.canvas_w : frame.scene.width, lit.empty() ? dl.canvas_h : frame.scene.height);
  if (!lit.empty()) {
    canvas.DrawPbgra(RectF{0, 0, static_cast<float>(canvas.w), static_cast<float>(canvas.h)}, lit, canvas.w, canvas.h, 1.0f);
  }
  const auto raw_widget = MakeSyntheticWidgetPbgra(ap.widget_img_w, ap.widget_img_h);
  const auto raw_bg = MakeSyntheticBgPbgra(160, 64, dark_preset);
  const auto raw_corner = MakeSyntheticFramePbgra(12, 12, true, dark_preset);
  const auto raw_edge = MakeSyntheticFramePbgra(24, 8, false, dark_preset);

  for (const DrawCommand& source : dl.commands) {
    if (!lit.empty() && SceneConsumes(source)) continue;
    DrawCommand c = source;
    if (!lit.empty()) {
      const float lift = SceneTextLift(theme, source, dpi_scale);
      c.rect.top -= lift;
      c.rect.bottom -= lift;
    }
    c.rect.left += frame.origin_x;
    c.rect.right += frame.origin_x;
    c.rect.top += frame.origin_y;
    c.rect.bottom += frame.origin_y;
    switch (c.kind) {
      case DrawOpKind::kPushRoundedClip:
        canvas.has_clip = true;
        canvas.clip_rect = c.rect;
        canvas.clip_radius = c.radius;
        break;
      case DrawOpKind::kPopClip:
        canvas.has_clip = false;
        break;
      case DrawOpKind::kDrawShadow:
        canvas.DrawShadow(c.rect, c.radius, c.shadow_sigma, c.color, c.opacity);
        break;
      case DrawOpKind::kFillRoundedRect: {
        const MaterialSpec* mat = nullptr;
        if (c.material_id != 0) {
          for (const MaterialSpec& m : dl.materials) {
            if (m.id == c.material_id) {
              mat = &m;
              break;
            }
          }
        }
        canvas.FillRoundedRect(c.rect, c.radius, c.color, c.opacity, mat);
        break;
      }
      case DrawOpKind::kStrokeRoundedRect:
        canvas.StrokeRoundedRect(c.rect, c.radius, c.stroke_width, c.color, c.opacity);
        break;
      case DrawOpKind::kDrawText: {
        RectF bar{c.rect.left, c.rect.top + c.rect.Height() * 0.25f,
                  c.rect.right, c.rect.bottom - c.rect.Height() * 0.25f};
        canvas.FillRoundedRect(bar, bar.Height() * 0.35f, c.color, c.opacity);
        break;
      }
      case DrawOpKind::kDrawMarker:
        canvas.DrawDiamondMarker(c.rect, c.color, c.opacity);
        break;
      case DrawOpKind::kDrawBitmap: {
        const int dw = std::max(1, static_cast<int>(std::lround(c.rect.Width())));
        const int dh = std::max(1, static_cast<int>(std::lround(c.rect.Height())));
        const std::vector<uint8_t>* src = &raw_widget;
        int sw = ap.widget_img_w, sh = ap.widget_img_h;
        if (c.asset_id == 10) {
          src = &raw_bg;
          sw = 160;
          sh = 64;
        } else if (c.asset_id == 20 || c.asset_id == 22 || c.asset_id == 25 || c.asset_id == 27) {
          src = &raw_corner;
          sw = 12;
          sh = 12;
        } else if (c.asset_id >= 20 && c.asset_id <= 27) {
          src = &raw_edge;
          sw = 24;
          sh = 8;
        }
        std::vector<uint8_t> scaled;
        if (ResizePbgraLinearLanczos3(src->data(), sw, sh, dw, dh, scaled)) {
          canvas.DrawPbgra(c.rect, scaled, dw, dh, c.opacity);
        }
        break;
      }
    }
  }

  for (const PostProcessPass& pass : dl.post_passes) {
    canvas.ApplyPostProcess(pass, dl.panel_x, dl.panel_y, dl.panel_w, dl.panel_h);
  }

  if (!WritePngRgba(out_path, canvas.w, canvas.h, canvas.rgba)) {
    std::cerr << "Failed to write PNG: " << out_path << "\n";
    return 1;
  }
  std::cout << "Rendered " << out_path << " (" << canvas.w << "x" << canvas.h
            << ", commands=" << dl.commands.size() << ")\n";

  if (!diff_ref.empty()) {
    int rw = 0, rh = 0;
    std::vector<uint8_t> ref_rgba;
    if (!ReadStoredPngRgba(diff_ref, rw, rh, ref_rgba)) {
      std::cerr << "Diff failed: unable to read reference PNG " << diff_ref << "\n";
      return 2;
    }
    if (rw != canvas.w || rh != canvas.h) {
      std::cerr << "Diff failed: size mismatch (" << canvas.w << "x" << canvas.h
                << " vs ref " << rw << "x" << rh << ")\n";
      return 2;
    }
    int max_diff = 0;
    double sq_sum = 0.0;
    for (size_t i = 0; i < canvas.rgba.size(); ++i) {
      // 颜色按预乘值比较，否则几乎透明的像素差一级也会被放大
      auto value = [i](const std::vector<uint8_t>& px) {
        return i % 4 == 3 ? static_cast<int>(px[i]) : (px[i] * px[i / 4 * 4 + 3] + 127) / 255;
      };
      const int d = std::abs(value(canvas.rgba) - value(ref_rgba));
      max_diff = std::max(max_diff, d);
      sq_sum += static_cast<double>(d) * d;
    }
    const double rmse = std::sqrt(sq_sum / static_cast<double>(canvas.rgba.size()));
    std::cout << "Diff vs " << diff_ref << ": max_diff=" << max_diff << ", rmse=" << rmse << "\n";
    if (max_diff > max_diff_allowed) return 2;
  }
  return 0;
}
