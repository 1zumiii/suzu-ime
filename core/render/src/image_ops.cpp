#include "suzu/render/image_ops.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <new>

namespace suzu::render {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr uint32_t kMaxSide = 16384;

const std::array<float, 256>& SrgbToLinearTable() {
  static const std::array<float, 256> lut = []() {
    std::array<float, 256> t{};
    for (int i = 0; i < 256; ++i) {
      const float s = static_cast<float>(i) / 255.0f;
      t[static_cast<size_t>(i)] =
          (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
    }
    return t;
  }();
  return lut;
}

inline float LinearToSrgb(float l) noexcept {
  if (l <= 0.0f) return 0.0f;
  if (l >= 1.0f) return 1.0f;
  return (l <= 0.0031308f) ? (l * 12.92f) : (1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
}

inline float Lanczos3(float x) noexcept {
  x = std::fabs(x);
  if (x < 1e-6f) return 1.0f;
  if (x >= 3.0f) return 0.0f;
  const float pix = kPi * x;
  return (std::sin(pix) / pix) * (std::sin(pix / 3.0f) / (pix / 3.0f));
}

struct AxisWeights {
  std::vector<int> start;
  std::vector<int> count;
  std::vector<int> offset;
  std::vector<float> weights;
};

AxisWeights BuildLanczosWeights(int src_len, int dst_len) {
  AxisWeights aw;
  aw.start.resize(static_cast<size_t>(dst_len));
  aw.count.resize(static_cast<size_t>(dst_len));
  aw.offset.resize(static_cast<size_t>(dst_len));
  const float scale = (dst_len < src_len) ? (static_cast<float>(dst_len) / src_len) : 1.0f;
  const float support = 3.0f / scale;
  const float inv_scale = static_cast<float>(src_len) / dst_len;
  for (int i = 0; i < dst_len; ++i) {
    const float center = (static_cast<float>(i) + 0.5f) * inv_scale - 0.5f;
    const int left = std::max(0, static_cast<int>(std::floor(center - support)));
    const int right = std::min(src_len - 1, static_cast<int>(std::ceil(center + support)));
    aw.start[static_cast<size_t>(i)] = left;
    aw.count[static_cast<size_t>(i)] = right - left + 1;
    aw.offset[static_cast<size_t>(i)] = static_cast<int>(aw.weights.size());
    float sum = 0.0f;
    for (int j = left; j <= right; ++j) {
      const float w = Lanczos3((static_cast<float>(j) - center) * scale);
      aw.weights.push_back(w);
      sum += w;
    }
    if (std::fabs(sum) > 1e-6f) {
      const float inv = 1.0f / sum;
      for (int k = 0; k < aw.count[static_cast<size_t>(i)]; ++k) {
        aw.weights[static_cast<size_t>(aw.offset[static_cast<size_t>(i)] + k)] *= inv;
      }
    }
  }
  return aw;
}

void BoxLine(const float* in, float* out, int n, int stride, int rr) {
  if (rr <= 0) {
    for (int i = 0; i < n; ++i) out[i * stride] = in[i * stride];
    return;
  }
  const float inv = 1.0f / static_cast<float>(2 * rr + 1);
  float acc = 0;
  for (int k = 0; k <= rr && k < n; ++k) acc += in[k * stride];
  for (int i = 0; i < n; ++i) {
    out[i * stride] = acc * inv;
    const int add = i + rr + 1;
    if (add < n) acc += in[add * stride];
    const int sub = i - rr;
    if (sub >= 0) acc -= in[sub * stride];
  }
}

}  // namespace

bool ResizePbgraLinearLanczos3(const uint8_t* src_pbgra,
                               int src_w, int src_h,
                               int dst_w, int dst_h,
                               std::vector<uint8_t>& out_pbgra,
                               ResizeOptions opt) {
  out_pbgra.clear();
  if (src_pbgra == nullptr || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
      uint32_t(src_w) > kMaxSide || uint32_t(src_h) > kMaxSide ||
      uint32_t(dst_w) > kMaxSide || uint32_t(dst_h) > kMaxSide) {
    return false;
  }
  try {
    const auto& lut = SrgbToLinearTable();
    const size_t src_n = static_cast<size_t>(src_w) * src_h;
    const size_t mid_n = static_cast<size_t>(dst_w) * src_h;
    const size_t dst_n = static_cast<size_t>(dst_w) * dst_h;

    std::vector<float> lin(src_n * 4);
    for (size_t i = 0; i < src_n; ++i) {
      const size_t p = i * 4;
      const uint8_t a8 = src_pbgra[p + 3];
      if (a8 == 0) {
        lin[p] = lin[p + 1] = lin[p + 2] = lin[p + 3] = 0.0f;
        continue;
      }
      const float af = static_cast<float>(a8) / 255.0f;
      const int sb = std::min(255, (static_cast<int>(src_pbgra[p + 0]) * 255 + a8 / 2) / a8);
      const int sg = std::min(255, (static_cast<int>(src_pbgra[p + 1]) * 255 + a8 / 2) / a8);
      const int sr = std::min(255, (static_cast<int>(src_pbgra[p + 2]) * 255 + a8 / 2) / a8);
      lin[p + 0] = lut[static_cast<size_t>(sb)] * af;
      lin[p + 1] = lut[static_cast<size_t>(sg)] * af;
      lin[p + 2] = lut[static_cast<size_t>(sr)] * af;
      lin[p + 3] = af;
    }

    const AxisWeights wx = BuildLanczosWeights(src_w, dst_w);
    std::vector<float> mid(mid_n * 4);
    for (int y = 0; y < src_h; ++y) {
      const float* row = lin.data() + static_cast<size_t>(y) * src_w * 4;
      float* dst_row = mid.data() + static_cast<size_t>(y) * dst_w * 4;
      for (int x = 0; x < dst_w; ++x) {
        const int s0 = wx.start[static_cast<size_t>(x)];
        const int cnt = wx.count[static_cast<size_t>(x)];
        const float* w = wx.weights.data() + wx.offset[static_cast<size_t>(x)];
        float b = 0, g = 0, r = 0, a = 0;
        for (int k = 0; k < cnt; ++k) {
          const float wk = w[k];
          const float* sp = row + static_cast<size_t>(s0 + k) * 4;
          b += sp[0] * wk;
          g += sp[1] * wk;
          r += sp[2] * wk;
          a += sp[3] * wk;
        }
        a = std::clamp(a, 0.0f, 1.0f);
        dst_row[static_cast<size_t>(x) * 4 + 0] = std::clamp(b, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 1] = std::clamp(g, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 2] = std::clamp(r, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 3] = a;
      }
    }

    const AxisWeights wy = BuildLanczosWeights(src_h, dst_h);
    std::vector<float> res(dst_n * 4);
    for (int y = 0; y < dst_h; ++y) {
      const int s0 = wy.start[static_cast<size_t>(y)];
      const int cnt = wy.count[static_cast<size_t>(y)];
      const float* w = wy.weights.data() + wy.offset[static_cast<size_t>(y)];
      float* dst_row = res.data() + static_cast<size_t>(y) * dst_w * 4;
      for (int x = 0; x < dst_w; ++x) {
        float b = 0, g = 0, r = 0, a = 0;
        for (int k = 0; k < cnt; ++k) {
          const float wk = w[k];
          const float* sp = mid.data() + (static_cast<size_t>(s0 + k) * dst_w + x) * 4;
          b += sp[0] * wk;
          g += sp[1] * wk;
          r += sp[2] * wk;
          a += sp[3] * wk;
        }
        a = std::clamp(a, 0.0f, 1.0f);
        dst_row[static_cast<size_t>(x) * 4 + 0] = std::clamp(b, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 1] = std::clamp(g, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 2] = std::clamp(r, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 3] = a;
      }
    }

    const bool sharpen = (dst_w < src_w || dst_h < src_h) && opt.sharpen_amount > 0.0f;
    out_pbgra.assign(dst_n * 4, 0);
    for (int y = 0; y < dst_h; ++y) {
      for (int x = 0; x < dst_w; ++x) {
        const size_t p = (static_cast<size_t>(y) * dst_w + x) * 4;
        const float a = res[p + 3];
        if (a <= 1e-4f) continue;
        float lb = res[p + 0] / a;
        float lg = res[p + 1] / a;
        float lr = res[p + 2] / a;
        if (sharpen && a > 0.05f) {
          float sb = 0, sg = 0, sr = 0, sa = 0;
          for (int dy = -1; dy <= 1; ++dy) {
            const int yy = std::clamp(y + dy, 0, dst_h - 1);
            const float wyk = (dy == 0) ? 2.0f : 1.0f;
            for (int dx = -1; dx <= 1; ++dx) {
              const int xx = std::clamp(x + dx, 0, dst_w - 1);
              const float k = wyk * ((dx == 0) ? 2.0f : 1.0f);
              const size_t q = (static_cast<size_t>(yy) * dst_w + xx) * 4;
              sb += res[q + 0] * k;
              sg += res[q + 1] * k;
              sr += res[q + 2] * k;
              sa += res[q + 3] * k;
            }
          }
          if (sa > 1e-4f) {
            const float inv_sa = 1.0f / sa;
            lb = std::clamp(lb + opt.sharpen_amount * (lb - sb * inv_sa), 0.0f, 1.0f);
            lg = std::clamp(lg + opt.sharpen_amount * (lg - sg * inv_sa), 0.0f, 1.0f);
            lr = std::clamp(lr + opt.sharpen_amount * (lr - sr * inv_sa), 0.0f, 1.0f);
          }
        }
        const float srgb_b = LinearToSrgb(lb);
        const float srgb_g = LinearToSrgb(lg);
        const float srgb_r = LinearToSrgb(lr);
        out_pbgra[p + 0] = static_cast<uint8_t>(std::lround(std::clamp(srgb_b * a, 0.0f, 1.0f) * 255.0f));
        out_pbgra[p + 1] = static_cast<uint8_t>(std::lround(std::clamp(srgb_g * a, 0.0f, 1.0f) * 255.0f));
        out_pbgra[p + 2] = static_cast<uint8_t>(std::lround(std::clamp(srgb_r * a, 0.0f, 1.0f) * 255.0f));
        out_pbgra[p + 3] = static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
      }
    }
    return true;
  } catch (const std::bad_alloc&) {
    out_pbgra.clear();
    return false;
  }
}

std::array<int, 3> BoxBlurRadii(float sigma) noexcept {
  std::array<int, 3> out{0, 0, 0};
  if (!(sigma > 0.2f)) return out;
  constexpr int n = 3;
  const double s2 = static_cast<double>(sigma) * sigma;
  int wl = static_cast<int>(std::floor(std::sqrt(12.0 * s2 / n + 1.0)));
  if (wl % 2 == 0) --wl;
  const int wu = wl + 2;
  const double m_ideal = (12.0 * s2 - n * wl * wl - 4.0 * n * wl - 3.0 * n) / (-4.0 * wl - 4.0);
  const int m = static_cast<int>(std::lround(m_ideal));
  for (int i = 0; i < n; ++i) out[i] = ((i < m ? wl : wu) - 1) / 2;
  return out;
}

std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, const Corners& corners, float sigma,
                                            int& pad) {
  const std::array<int, 3> radii = BoxBlurRadii(sigma);
  pad = radii[0] + radii[1] + radii[2] + 1;
  if (shape_w <= 0 || shape_h <= 0) return {};
  const int w = shape_w + 2 * pad;
  const int h = shape_h + 2 * pad;
  std::vector<float> a(static_cast<size_t>(w) * h, 0.0f);
  std::vector<float> b(a.size(), 0.0f);
  const float hw = shape_w * 0.5f;
  const float hh = shape_h * 0.5f;
  const float cx = pad + hw;
  const float cy = pad + hh;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const size_t at = y + 0.5f < cy ? (x + 0.5f < cx ? 0 : 1) : (x + 0.5f < cx ? 3 : 2);
      const float r = std::clamp(corners[at], 0.0f, std::min(hw, hh));
      const float qx = std::fabs(x + 0.5f - cx) - (hw - r);
      const float qy = std::fabs(y + 0.5f - cy) - (hh - r);
      const float ox = std::max(qx, 0.0f);
      const float oy = std::max(qy, 0.0f);
      const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
      a[static_cast<size_t>(y) * w + x] = std::clamp(0.5f - d, 0.0f, 1.0f);
    }
  }
  for (int rr : radii) {
    if (rr <= 0) continue;
    for (int y = 0; y < h; ++y) {
      BoxLine(&a[static_cast<size_t>(y) * w], &b[static_cast<size_t>(y) * w], w, 1, rr);
    }
    for (int x = 0; x < w; ++x) {
      BoxLine(&b[x], &a[x], h, w, rr);
    }
  }
  std::vector<uint8_t> out(a.size());
  for (size_t i = 0; i < a.size(); ++i) {
    out[i] = static_cast<uint8_t>(std::lround(std::clamp(a[i], 0.0f, 1.0f) * 255.0f));
  }
  return out;
}

int ShadowMaskSpan(int span, float corner, int pad) noexcept {
  const int enough = 2 * (static_cast<int>(std::ceil(std::max(0.0f, corner))) + pad) + 3;
  return std::min(span, enough);
}

}  // namespace suzu::render
