// Headless 离屏渲染与像素回归工具（零平台依赖，直接输出标准 PNG 并支持与参考图逐像素比对）。
// 用法：suzu_render_headless --out <file.png> [--dpi 1.25] [--vertical] [--template pill] [--diff <ref.png>] [--max-diff 0]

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

  void FillRoundedRect(const RectF& r, float rad, Rgba color, float opacity) {
    const int x0 = std::max(0, static_cast<int>(std::floor(r.left - 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(r.top - 1.0f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(r.right + 1.0f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(r.bottom + 1.0f)));
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        const float d = SdfRoundedRect(x + 0.5f, y + 0.5f, r, rad);
        BlendPixel(x, y, color, std::clamp(0.5f - d, 0.0f, 1.0f) * opacity);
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

}  // namespace

int main(int argc, char** argv) {
  std::string out_path = "suzu_headless.png";
  std::string diff_ref;
  int max_diff_allowed = 0;
  float dpi_scale = 1.25f;
  bool vertical = false;
  bool pill = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--out" && i + 1 < argc) out_path = argv[++i];
    else if (arg == "--diff" && i + 1 < argc) diff_ref = argv[++i];
    else if (arg == "--max-diff" && i + 1 < argc) max_diff_allowed = std::atoi(argv[++i]);
    else if (arg == "--dpi" && i + 1 < argc) dpi_scale = std::strtof(argv[++i], nullptr);
    else if (arg == "--vertical") vertical = true;
    else if (arg == "--template" && i + 1 < argc) pill = (std::string(argv[++i]) == "pill");
  }

  CandidateSnapshot snap;
  snap.preedit = "shu ru fa";
  snap.highlighted = 0;
  snap.page_no = 0;
  snap.is_last_page = false;
  snap.candidates = {
      {"1", "shurufa", "ai \xE2\x97\x87"},
      {"2", "shuru", ""},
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

  RenderSession session;
  TextMeasurer measurer = [](std::string_view s, TextRole, float px, int) {
    return TextMetrics{static_cast<float>(s.size()) * px * 0.52f, px * 1.25f, px * 0.9f};
  };
  const DisplayList& dl = session.Build(snap, ap, dpi_scale, measurer, &pipe);

  Canvas canvas(dl.canvas_w, dl.canvas_h);
  const auto raw_widget = MakeSyntheticWidgetPbgra(ap.widget_img_w, ap.widget_img_h);

  for (const DrawCommand& c : dl.commands) {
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
      case DrawOpKind::kFillRoundedRect:
        canvas.FillRoundedRect(c.rect, c.radius, c.color, c.opacity);
        break;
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
        std::vector<uint8_t> scaled;
        if (ResizePbgraLinearLanczos3(raw_widget.data(), ap.widget_img_w, ap.widget_img_h,
                                      dw, dh, scaled)) {
          canvas.DrawPbgra(c.rect, scaled, dw, dh, c.opacity);
        }
        break;
      }
    }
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
      const int d = std::abs(static_cast<int>(canvas.rgba[i]) - static_cast<int>(ref_rgba[i]));
      max_diff = std::max(max_diff, d);
      sq_sum += static_cast<double>(d) * d;
    }
    const double rmse = std::sqrt(sq_sum / static_cast<double>(canvas.rgba.size()));
    std::cout << "Diff vs " << diff_ref << ": max_diff=" << max_diff << ", rmse=" << rmse << "\n";
    if (max_diff > max_diff_allowed) return 2;
  }
  return 0;
}
