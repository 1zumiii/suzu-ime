#include "suzu/render/pixel_text.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace suzu::render::pixel_text {

namespace {

bool Colored(const uint8_t* p, const Ink& ink) noexcept {
  for (size_t i = 0; i < 3; ++i) {
    if (std::abs(p[i] - ink[i] * p[3] / 255) > 3) return true;
  }
  return false;
}

}  // namespace

float OwnGrid(std::string_view family) noexcept {
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  const auto letter = [&](char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || static_cast<unsigned char>(c) >= 0x80; };
  for (size_t i = 0; i < family.size();) {
    if (!letter(family[i])) {
      ++i;
      continue;
    }
    size_t end = i;
    while (end < family.size() && letter(family[end])) ++end;
    const std::string_view word = family.substr(i, end - i);
    i = end;
    if (word.size() < 3 || word.size() > 4 || word.substr(word.size() - 2) != "px" || !digit(word[0]) || !digit(word[word.size() - 3])) continue;
    const int n = word.size() == 3 ? word[0] - '0' : (word[0] - '0') * 10 + (word[1] - '0');
    return n >= 6 && n <= 48 ? static_cast<float>(n) : 0.0f;
  }
  return 0.0f;
}

float CellSize(float unit) noexcept {
  const float whole = std::round(unit);
  if (whole >= 1.0f && std::fabs(whole / unit - 1.0f) < 0.06f) return whole;
  return unit >= 1.0f ? unit : 0.0f;
}

void Harden(Block& b, bool local, const Ink& ink) {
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
      if (Colored(p, ink)) continue;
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

bool HasColor(const Block& b, const Ink& ink) {
  for (size_t i = 0; i < b.pixels.size(); i += 4) {
    if (Colored(&b.pixels[i], ink)) return true;
  }
  return false;
}

namespace {

// 轮廓从 a 到 b（细格），挪多少能让两头盖住边上那格的比例相同。居中有两种：正中落在格子线上，或落在格子中间；
// 取边上那格更接近盖住一半的，太满像被切平，太少又看不见
int Balance(int a, int b, int n) {
  const auto rim = [&](int offset) {
    const int over = ((b - a) + offset * 2) % (n * 2);
    return std::abs((over == 0 ? n * 2 : over) - n);
  };
  const int phase = rim(0) <= rim(n / 2) ? 0 : n / 2;
  const float middle = static_cast<float>(a + b) * 0.5f, step = static_cast<float>(n);
  const float to = std::round((middle - static_cast<float>(phase)) / step) * step + static_cast<float>(phase);
  return static_cast<int>(std::lround(to - middle));
}

}  // namespace

void Refine(Block& b, const Block& fine, int n, const Ink& ink) {
  if (n < 2 || fine.width != b.width * n || fine.height != b.height * n) return;
  for (size_t i = 0; i < b.pixels.size(); i += 4) {
    if (Colored(&b.pixels[i], ink)) std::fill_n(b.pixels.begin() + static_cast<ptrdiff_t>(i), 4, uint8_t{0});
  }
  const auto at = [&](int x, int y) { return &fine.pixels[(static_cast<size_t>(y) * fine.width + x) * 4]; };
  const auto colored = [&](int x) {
    for (int y = 0; y < fine.height; ++y) {
      if (at(x, y)[3] > 8 && Colored(at(x, y), ink)) return true;
    }
    return false;
  };
  for (int x0 = 0; x0 < fine.width;) {
    if (!colored(x0)) {
      ++x0;
      continue;
    }
    int x1 = x0 + 1;  // 连着的彩色列是一个 emoji
    while (x1 < fine.width && colored(x1)) ++x1;
    int left = x1, right = x0, top = fine.height, bottom = 0;
    for (int y = 0; y < fine.height; ++y) {
      for (int x = x0; x < x1; ++x) {
        if (at(x, y)[3] < 128) continue;
        left = std::min(left, x), right = std::max(right, x + 1);
        top = std::min(top, y), bottom = std::max(bottom, y + 1);
      }
    }
    const int dx = right > left ? Balance(left, right, n) : 0, dy = bottom > top ? Balance(top, bottom, n) : 0;
    const int from = std::max(0, x0 + dx) / n, to = std::min(b.width, (x1 + dx + n - 1) / n);
    for (int y = 0; y < b.height; ++y) {
      for (int x = from; x < to; ++x) {
        std::array<int, 4> sum{};
        for (int v = y * n - dy; v < (y + 1) * n - dy; ++v) {
          for (int u = x * n - dx; u < (x + 1) * n - dx; ++u) {
            if (v < 0 || v >= fine.height || u < x0 || u >= x1) continue;
            for (size_t i = 0; i < 4; ++i) sum[i] += at(u, v)[i];
          }
        }
        if (sum[3] == 0) continue;
        uint8_t* p = &b.pixels[(static_cast<size_t>(y) * b.width + x) * 4];
        for (size_t i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>((sum[i] + n * n / 2) / (n * n));
      }
    }
    x0 = x1;
  }
}

float MarkCell(float side, float cell) { return std::min(cell, std::max(1.0f, std::round(side / 11.0f))); }

Block Mark(MarkerKind kind, float side, float line, const Ink& ink) {
  const int r = std::clamp(static_cast<int>(std::lround((side - 1.0f) * 0.5f)), 2, 64), n = r * 2 + 1;
  const int thick = std::clamp(static_cast<int>(std::lround(line)), 1, std::max(1, r - 2));
  // 外框里空两圈，格子少时正中只剩一点，不然正常大小看着像网格。四瓣至少各占一格
  const int inside = std::max(kind == MarkerKind::kCombo ? 1 : 0, std::min(r * 45 / 100, r - thick - 2));
  Block b{n, n, std::vector<uint8_t>(static_cast<size_t>(n) * n * 4)};
  for (int y = -r; y <= r; ++y) {
    for (int x = -r; x <= r; ++x) {
      const int away = std::abs(x) + std::abs(y);
      const bool cut = std::abs(x) == std::abs(y);  // 四瓣之间的缝
      const bool ring = away <= r && away > r - thick;
      if (!(kind == MarkerKind::kPetals ? away <= r && !cut : ring || (away <= inside && !(kind == MarkerKind::kCombo && cut)))) continue;
      uint8_t* p = &b.pixels[(static_cast<size_t>(y + r) * n + (x + r)) * 4];
      std::copy(ink.begin(), ink.end(), p);
      p[3] = 255;
    }
  }
  return b;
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

}  // namespace suzu::render::pixel_text
