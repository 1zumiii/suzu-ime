#include "pixel_text.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace suzu::win::tip::pixel {

float OwnGrid(std::wstring_view family) noexcept {
  for (size_t i = 0; i < family.size();) {
    if (!std::iswalnum(family[i])) {
      ++i;
      continue;
    }
    size_t end = i;
    while (end < family.size() && std::iswalnum(family[end])) ++end;
    const std::wstring_view word = family.substr(i, end - i);
    i = end;
    if (word.size() < 3 || word.size() > 4 || word.substr(word.size() - 2) != L"px") continue;
    int n = 0;
    bool digits = true;
    for (const wchar_t c : word.substr(0, word.size() - 2)) {
      digits = digits && c >= L'0' && c <= L'9';
      n = n * 10 + (c - L'0');
    }
    return digits && n >= 6 && n <= 48 ? static_cast<float>(n) : 0.0f;
  }
  return 0.0f;
}

float CellSize(float unit) noexcept {
  const float whole = std::round(unit);
  if (whole >= 1.0f && std::fabs(whole / unit - 1.0f) < 0.06f) return whole;
  return unit >= 1.0f ? unit : 0.0f;
}

void Harden(Block& b, bool local) {
  const int w = b.width, h = b.height;
  std::vector<int> cover;
  if (local) {
    cover.resize(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < cover.size(); ++i) cover[i] = b.pixels[i * 4 + 3];
  }
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      uint8_t* p = &b.pixels[(static_cast<size_t>(y) * w + x) * 4];
      const int a = p[3];
      if (a == 0) continue;
      int least = 255 * 44;
      if (local) {
        int sum = 0;
        for (int v = std::max(0, y - 1); v <= std::min(h - 1, y + 1); ++v) {
          for (int u = std::max(0, x - 1); u <= std::min(w - 1, x + 1); ++u) sum += cover[static_cast<size_t>(v) * w + u];
        }
        least = std::min(255 * 80, 255 * 14 + sum * 85 / 9);
      }
      const bool keep = a * 100 >= least;
      for (int i = 0; i < 3; ++i) p[i] = keep ? static_cast<uint8_t>(std::min(255, p[i] * 255 / a)) : uint8_t{0};
      p[3] = keep ? 255 : 0;
    }
  }
}

Block Enlarge(const Block& from, float cell) {
  Block to;
  if (from.width <= 0 || from.height <= 0 || !(cell > 0.0f)) return to;
  to.width = static_cast<int>(std::ceil(static_cast<float>(from.width) * cell));
  to.height = static_cast<int>(std::ceil(static_cast<float>(from.height) * cell));
  to.pixels.resize(static_cast<size_t>(to.width) * to.height * 4);
  struct Span {
    int a, b, first;  // 从第 a 格到第 b 格，a 占 first / 256
  };
  const auto spans = [cell](int n, int most) {
    std::vector<Span> out(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
      const float start = static_cast<float>(i) / cell, end = static_cast<float>(i + 1) / cell;
      const int a = std::min(static_cast<int>(start), most - 1), b = std::min(static_cast<int>(end), most - 1);
      out[static_cast<size_t>(i)] = {a, b, b > a ? static_cast<int>(std::lround((static_cast<float>(b) - start) * cell * 256.0f)) : 256};
    }
    return out;
  };
  const std::vector<Span> xs = spans(to.width, from.width), ys = spans(to.height, from.height);
  const size_t row = static_cast<size_t>(from.width) * 4;
  uint8_t* o = to.pixels.data();
  for (const Span& v : ys) {
    const uint8_t *upper = &from.pixels[static_cast<size_t>(v.a) * row], *lower = &from.pixels[static_cast<size_t>(v.b) * row];
    for (const Span& h : xs) {
      for (int i = 0; i < 4; ++i) {
        const int one = upper[h.a * 4 + i] * h.first + upper[h.b * 4 + i] * (256 - h.first);
        const int two = lower[h.a * 4 + i] * h.first + lower[h.b * 4 + i] * (256 - h.first);
        *o++ = static_cast<uint8_t>((one * v.first + two * (256 - v.first) + 32768) >> 16);
      }
    }
  }
  return to;
}

}  // namespace suzu::win::tip::pixel
