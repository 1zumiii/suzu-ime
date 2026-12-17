#include "skin/skin_image.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <deque>
#include <numeric>
#include <unordered_map>

namespace suzu::input::skin {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Color {
    int r = 0, g = 0, b = 0;
    bool operator==(const Color & o) const { return r == o.r && g == o.g && b == o.b; }
};

uint32_t key(const uint8_t * p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
Color color_of(uint32_t k) { return {int(k >> 16 & 0xFF), int(k >> 8 & 0xFF), int(k & 0xFF)}; }
double dist(const Color & a, const Color & b) {
    const double dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
    return std::sqrt(dr * dr + dg * dg + db * db);
}
double dist(const uint8_t * p, const Color & c) { return dist(Color{p[0], p[1], p[2]}, c); }

struct Frames {
    const uint8_t * px;
    int w, h, n;
    size_t index(int f, int x, int y) const { return ((size_t)f * h + y) * w + x; }
    const uint8_t * at(int f, int x, int y) const { return px + index(f, x, y) * 4; }
};

// ---------------------------------------------------------------- 背景

struct Background {
    std::vector<Color> colors;
    double tol = 0;
};

// 以第一帧的边框定背景：最多的颜色为种子，边框上占 2% 以上的颜色都算进容差；横贯整幅的单色行或列（分隔线、地面线）也算背景。
// 边框大半已经透明时不做颜色抠图。
bool detect_background(const Frames & im, Background * out) {
    std::unordered_map<uint32_t, int> counts;
    int border = 0, opaque = 0;
    auto visit = [&](int x, int y) {
        const uint8_t * p = im.at(0, x, y);
        border++;
        if (p[3] < 128) return;
        opaque++;
        counts[key(p)]++;
    };
    for (int x = 0; x < im.w; x++) { visit(x, 0); if (im.h > 1) visit(x, im.h - 1); }
    for (int y = 1; y + 1 < im.h; y++) { visit(0, y); if (im.w > 1) visit(im.w - 1, y); }
    if (opaque * 2 < border || counts.empty()) return false;
    auto seed_it = std::max_element(counts.begin(), counts.end(), [](auto & a, auto & b) { return a.second < b.second; });
    const Color seed = color_of(seed_it->first);
    double spread = 0;
    for (auto & [k, n] : counts)
        if (n * 50 >= opaque) spread = std::max(spread, dist(color_of(k), seed));
    out->colors = {seed};
    out->tol = std::min(64.0, spread + 12);
    auto line_color = [&](bool row, int i, Color * c) {
        std::unordered_map<uint32_t, int> lc;
        const int n = row ? im.w : im.h;
        for (int j = 0; j < n; j++) {
            const uint8_t * p = row ? im.at(0, j, i) : im.at(0, i, j);
            if (p[3] >= 128) lc[key(p)]++;
        }
        if (lc.empty()) return false;
        auto top = std::max_element(lc.begin(), lc.end(), [](auto & a, auto & b) { return a.second < b.second; });
        if (top->second * 100 < n * 95) return false;
        *c = color_of(top->first);
        const uint8_t * a = row ? im.at(0, 0, i) : im.at(0, i, 0);
        const uint8_t * b = row ? im.at(0, im.w - 1, i) : im.at(0, i, im.h - 1);
        return dist(a, *c) <= out->tol && dist(b, *c) <= out->tol;
    };
    for (int pass = 0; pass < 2; pass++) {
        const int n = pass == 0 ? im.h : im.w;
        for (int i = 0; i < n; i++) {
            Color c;
            if (!line_color(pass == 0, i, &c)) continue;
            bool known = false;
            for (const Color & k : out->colors) known = known || dist(c, k) <= out->tol;
            if (!known && out->colors.size() < 6) out->colors.push_back(c);
        }
    }
    return true;
}

double bg_dist(const uint8_t * p, const Background & bg) {
    double d = 1e9;
    for (const Color & c : bg.colors) d = std::min(d, dist(p, c));
    return d;
}

// 从边缘连通的背景像素（逐帧）。完全透明的像素一律算背景。
void flood_background(const Frames & im, const Background * bg, std::vector<uint8_t> * mask) {
    mask->assign((size_t)im.w * im.h * im.n, 0);
    for (int f = 0; f < im.n; f++) {
        auto match = [&](int x, int y) {
            const uint8_t * p = im.at(f, x, y);
            return p[3] < 16 || (bg && p[3] >= 128 && bg_dist(p, *bg) <= bg->tol);
        };
        std::deque<std::pair<int, int>> q;
        auto push = [&](int x, int y) {
            const size_t i = im.index(f, x, y);
            if ((*mask)[i] || !match(x, y)) return;
            (*mask)[i] = 1;
            q.emplace_back(x, y);
        };
        for (int x = 0; x < im.w; x++) { push(x, 0); push(x, im.h - 1); }
        for (int y = 0; y < im.h; y++) { push(0, y); push(im.w - 1, y); }
        while (!q.empty()) {
            auto [x, y] = q.front();
            q.pop_front();
            if (x > 0) push(x - 1, y);
            if (x + 1 < im.w) push(x + 1, y);
            if (y > 0) push(x, y - 1);
            if (y + 1 < im.h) push(x, y + 1);
        }
        // 被图形围住的透明像素也算背景
        for (int y = 0; y < im.h; y++)
            for (int x = 0; x < im.w; x++)
                if (im.at(f, x, y)[3] < 16) (*mask)[im.index(f, x, y)] = 1;
    }
}

// ---------------------------------------------------------------- 像素网格

struct Grid {
    double cell = 0, fx = 0, fy = 0;
    int nx = 0, ny = 0;
};

// 边的位置直方图上，周期 p 的对齐程度（0～1）与相位
std::pair<double, double> periodicity(const std::vector<double> & hist, double p) {
    std::complex<double> z = 0;
    double total = 0;
    for (size_t e = 0; e < hist.size(); e++) {
        if (hist[e] == 0) continue;
        z += hist[e] * std::polar(1.0, 2 * kPi * (double)e / p);
        total += hist[e];
    }
    if (total == 0) return {0, 0};
    z /= total;
    double phase = std::arg(z) / (2 * kPi) * p;
    phase = std::fmod(phase + p, p);
    return {std::abs(z), phase};
}

class GridFinder {
public:
    GridFinder(const Frames & im, const std::vector<int16_t> & q) : im_(im), q_(q) {
        hx_.assign(im.w, 0);
        hy_.assign(im.h, 0);
        for (int f = 0; f < im.n; f++)
            for (int y = 0; y < im.h; y++)
                for (int x = 0; x < im.w; x++) {
                    const int16_t v = q[im.index(f, x, y)];
                    if (x > 0 && v != q[im.index(f, x - 1, y)]) hx_[x]++;
                    if (y > 0 && v != q[im.index(f, x, y - 1)]) hy_[y]++;
                }
    }

    Grid make(double p) const {
        Grid g;
        g.cell = p;
        g.fx = periodicity(hx_, p).second;
        g.fy = periodicity(hy_, p).second;
        g.fx -= p * std::ceil(g.fx / p);
        g.fy -= p * std::ceil(g.fy / p);
        g.nx = (int)std::ceil((im_.w - g.fx) / p);
        g.ny = (int)std::ceil((im_.h - g.fy) / p);
        return g;
    }

    // 一格的取值：格子内部（四周各缩进 inset 格宽）出现最多的颜色，-1 为透明
    int16_t sample(const Grid & g, int f, int gx, int gy, double inset) const {
        const double x0 = g.fx + gx * g.cell, y0 = g.fy + gy * g.cell;
        int xa = std::max(0, (int)std::floor(x0 + inset * g.cell)), xb = std::min(im_.w, (int)std::ceil(x0 + (1 - inset) * g.cell));
        int ya = std::max(0, (int)std::floor(y0 + inset * g.cell)), yb = std::min(im_.h, (int)std::ceil(y0 + (1 - inset) * g.cell));
        std::unordered_map<int, int> c;
        for (int y = ya; y < yb; y++)
            for (int x = xa; x < xb; x++) c[q_[im_.index(f, x, y)]]++;
        if (c.empty()) return -1;
        return (int16_t)std::max_element(c.begin(), c.end(), [](auto & a, auto & b) { return a.second < b.second; })->first;
    }

    // 格子内部与取值一致的比例（两边都透明的像素不计）。动图在各帧里均匀抽最多 12 帧
    double agreement(const Grid & g) const {
        long agree = 0, total = 0;
        const int step = std::max(1, im_.n / 12);
        for (int f = 0; f < im_.n; f += step)
        for (int gy = 0; gy < g.ny; gy++)
            for (int gx = 0; gx < g.nx; gx++) {
                const int16_t v = sample(g, f, gx, gy, 0.25);
                const double x0 = g.fx + gx * g.cell, y0 = g.fy + gy * g.cell;
                const int xa = std::max(0, (int)std::floor(x0 + 0.2 * g.cell)), xb = std::min(im_.w, (int)std::ceil(x0 + 0.8 * g.cell));
                const int ya = std::max(0, (int)std::floor(y0 + 0.2 * g.cell)), yb = std::min(im_.h, (int)std::ceil(y0 + 0.8 * g.cell));
                for (int y = ya; y < yb; y++)
                    for (int x = xa; x < xb; x++) {
                        const int16_t u = q_[im_.index(f, x, y)];
                        if (u < 0 && v < 0) continue;
                        total++;
                        agree += u == v;
                    }
            }
        return total ? (double)agree / total : 0;
    }

    // 找格子边长：边的位置按候选周期对齐程度取峰，再用格子内部的一致率挑出最大的可信边长
    bool find(Grid * out) const {
        const double pmax = std::min(64.0, std::min(im_.w, im_.h) / 3.0);   // 一格超过 64 像素的像素画少见，不再往上找
        if (pmax < 2) return false;
        std::vector<std::pair<double, double>> scores;
        for (double p = 2.0; p <= pmax; p += 0.01) {
            const double s = (periodicity(hx_, p).first + periodicity(hy_, p).first) / 2;
            scores.emplace_back(p, s);
        }
        std::vector<std::pair<double, double>> peaks;
        for (size_t i = 1; i + 1 < scores.size(); i++)
            if (scores[i].second >= 0.3 && scores[i].second >= scores[i - 1].second && scores[i].second >= scores[i + 1].second)
                peaks.push_back(scores[i]);
        std::sort(peaks.begin(), peaks.end(), [](auto & a, auto & b) { return a.second > b.second; });
        if (peaks.size() > 12) peaks.resize(12);
        std::vector<std::pair<double, double>> rated;  // (边长, 一致率)
        double best = 0;
        for (auto & [p, s] : peaks) {
            const Grid g = make(p);
            if (g.nx < 3 || g.ny < 3 || g.nx > 512 || g.ny > 512) continue;
            const double a = agreement(g);
            rated.emplace_back(p, a);
            best = std::max(best, a);
        }
        double pick = 0;
        for (auto & [p, a] : rated)
            if (a >= 0.88 && a >= best - 0.03) pick = std::max(pick, p);
        if (pick == 0) return false;
        Grid chosen = make(pick);
        double chosen_a = agreement(chosen);
        for (double p = pick - 0.12; p <= pick + 0.12; p += 0.01) {
            if (p < 2) continue;
            const Grid g = make(p);
            if (g.nx < 3 || g.ny < 3) continue;
            const double a = agreement(g);
            if (a > chosen_a) { chosen = g; chosen_a = a; }
        }
        *out = chosen;
        return true;
    }

private:
    const Frames & im_;
    const std::vector<int16_t> & q_;
    std::vector<double> hx_, hy_;
};

// 颜色归并：数量多的颜色依次入表，与表里颜色相距 28 以内的并入。只收占不透明像素 1.5% 以上的颜色，
// 少量的过渡色（抗锯齿、缩放产生的接缝）归到最近的主色。主色覆盖不到八成五时不当像素画。
bool build_palette(const Frames & im, const std::vector<uint8_t> & bg, std::vector<Color> * pal, std::vector<int16_t> * q) {
    std::unordered_map<uint32_t, long> counts;
    long total = 0;
    for (int f = 0; f < im.n; f++)
        for (int y = 0; y < im.h; y++)
            for (int x = 0; x < im.w; x++) {
                if (bg[im.index(f, x, y)]) continue;
                const uint8_t * p = im.at(f, x, y);
                if (p[3] < 128) continue;
                counts[key(p)]++;
                total++;
            }
    if (total == 0) return false;
    std::vector<std::pair<uint32_t, long>> sorted(counts.begin(), counts.end());
    std::sort(sorted.begin(), sorted.end(), [](auto & a, auto & b) { return a.second > b.second || (a.second == b.second && a.first < b.first); });
    pal->clear();
    long covered = 0;
    for (auto & [k, n] : sorted) {
        const Color c = color_of(k);
        bool near = false;
        for (const Color & p : *pal) near = near || dist(c, p) <= 28;
        if (near) { covered += n; continue; }
        if (n * 1000 < total * 15 || pal->size() >= 32) continue;
        pal->push_back(c);
        covered += n;
    }
    if (pal->empty() || covered * 100 < total * 85) return false;
    q->assign((size_t)im.w * im.h * im.n, -1);
    std::unordered_map<uint32_t, int16_t> cache;
    for (int f = 0; f < im.n; f++)
        for (int y = 0; y < im.h; y++)
            for (int x = 0; x < im.w; x++) {
                const size_t i = im.index(f, x, y);
                const uint8_t * p = im.at(f, x, y);
                if (bg[i] || p[3] < 128) continue;
                const uint32_t k = key(p);
                auto it = cache.find(k);
                if (it == cache.end()) {
                    int16_t best = 0;
                    for (size_t j = 1; j < pal->size(); j++)
                        if (dist(p, (*pal)[j]) < dist(p, (*pal)[best])) best = (int16_t)j;
                    it = cache.emplace(k, best).first;
                }
                (*q)[i] = it->second;
            }
    return true;
}

std::string hex(const Color & c) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%02x%02x%02x", c.r, c.g, c.b);
    return buf;
}

// 一格一像素的第一帧转成 SVG：每种颜色一条路径，同色的横向连续格合成一段
std::string to_svg(const Result & r) {
    std::vector<std::pair<uint32_t, std::string>> paths;
    std::unordered_map<uint32_t, size_t> at;
    for (int y = 0; y < r.height; y++) {
        int x = 0;
        while (x < r.width) {
            const uint8_t * p = &r.rgba[((size_t)y * r.width + x) * 4];
            if (p[3] == 0) { x++; continue; }
            const uint32_t k = key(p);
            int n = 1;
            while (x + n < r.width) {
                const uint8_t * s = &r.rgba[((size_t)y * r.width + x + n) * 4];
                if (s[3] == 0 || key(s) != k) break;
                n++;
            }
            auto it = at.find(k);
            if (it == at.end()) {
                it = at.emplace(k, paths.size()).first;
                paths.emplace_back(k, std::string());
            }
            paths[it->second].second += "M" + std::to_string(x) + " " + std::to_string(y) + "h" + std::to_string(n) + "v1h-" +
                                         std::to_string(n) + "z";
            x += n;
        }
    }
    const std::string w = std::to_string(r.width), h = std::to_string(r.height);
    std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + w + "\" height=\"" + h + "\" viewBox=\"0 0 " + w + " " +
                      h + "\" shape-rendering=\"crispEdges\">";
    for (auto & [k, d] : paths) svg += "<path fill=\"" + hex(color_of(k)) + "\" d=\"" + d + "\"/>";
    svg += "</svg>\n";
    return svg;
}

// 裁到所有帧不透明部分的并集
bool crop(Result * r) {
    int x0 = r->width, y0 = r->height, x1 = -1, y1 = -1;
    for (int f = 0; f < r->frames; f++)
        for (int y = 0; y < r->height; y++)
            for (int x = 0; x < r->width; x++)
                if (r->rgba[(((size_t)f * r->height + y) * r->width + x) * 4 + 3]) {
                    x0 = std::min(x0, x); y0 = std::min(y0, y);
                    x1 = std::max(x1, x); y1 = std::max(y1, y);
                }
    if (x1 < 0) return false;
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (w == r->width && h == r->height) return true;
    std::vector<uint8_t> out((size_t)w * h * r->frames * 4);
    for (int f = 0; f < r->frames; f++)
        for (int y = 0; y < h; y++)
            std::copy_n(&r->rgba[(((size_t)f * r->height + y0 + y) * r->width + x0) * 4], (size_t)w * 4,
                        &out[(((size_t)f * h + y) * w) * 4]);
    r->rgba.swap(out);
    r->width = w;
    r->height = h;
    return true;
}

// 精确放大的像素画（最近邻放大，每格 k×k 完全同色）：相邻像素不同处就是格线，内部游程长度的最大公约数即格宽，
// 格线相位须一致。渐变色多的像素画（天空、长卷背景）走不了调色板，靠这条路识别；照片的公约数很快变成 1。
bool exact_grid(const Frames & im, const std::vector<uint8_t> & mask, int * cell, int * ox, int * oy) {
    auto value = [&](int f, int x, int y) -> uint32_t {
        const size_t i = im.index(f, x, y);
        if (mask[i] || im.px[i * 4 + 3] < 16) return 0;
        const uint8_t * p = im.px + i * 4;
        return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    };
    int g = 0;
    auto runs = [&](int len, auto && at) {
        int start = 0;
        for (int i = 1; i <= len; i++) {
            if (i < len && at(i) == at(i - 1)) continue;
            if (start > 0 && i < len) g = std::gcd(g, i - start);
            start = i;
        }
    };
    for (int f = 0; f < im.n; f++) {
        for (int y = 0; y < im.h && g != 1; y++) runs(im.w, [&](int x) { return value(f, x, y); });
        for (int x = 0; x < im.w && g != 1; x++) runs(im.h, [&](int y) { return value(f, x, y); });
    }
    if (g < 2 || g > 64) return false;
    // 格线相位：所有格线位置对 g 取余须相同
    int px = -1, py = -1;
    bool ok = true;
    for (int f = 0; f < im.n && ok; f++)
        for (int y = 0; y < im.h && ok; y++)
            for (int x = 0; x < im.w && ok; x++) {
                const uint32_t v = value(f, x, y);
                if (x > 0 && v != value(f, x - 1, y)) {
                    if (px < 0) px = x % g;
                    ok = x % g == px;
                }
                if (ok && y > 0 && v != value(f, x, y - 1)) {
                    if (py < 0) py = y % g;
                    ok = y % g == py;
                }
            }
    if (!ok) return false;
    *cell = g;
    *ox = px < 0 ? 0 : px;
    *oy = py < 0 ? 0 : py;
    return true;
}

}  // namespace

bool process(const uint8_t * rgba, int width, int height, int frames, const Options & opt, Result * out) {
    if (!rgba || !out || width <= 0 || height <= 0 || frames <= 0) return false;
    if (width > kMaxSide || height > kMaxSide || frames > kMaxFrames ||
        (int64_t)width * height * frames > kMaxTotalPixels)
        return false;
    const Frames im{rgba, width, height, frames};
    Background bg;
    const bool keyed = opt.remove_background && detect_background(im, &bg);
    std::vector<uint8_t> mask;
    flood_background(im, keyed ? &bg : nullptr, &mask);

    Result r;
    r.width = width;
    r.height = height;
    r.frames = frames;
    if (keyed)
        for (size_t i = 0; i < mask.size() && !r.background_removed; i++)
            r.background_removed = mask[i] && rgba[i * 4 + 3] >= 128;

    std::vector<Color> pal;
    std::vector<int16_t> q;
    Grid grid;
    bool pixel = false;
    int ek = 0, eox = 0, eoy = 0;
    if (opt.pixel_art && (int64_t)width * height * frames <= 16LL * 1000 * 1000 && exact_grid(im, mask, &ek, &eox, &eoy)) {
        // 格从 x0、y0 开始（相位不为 0 时第一格只露出一部分），每格取中心像素
        const int x0 = eox > 0 ? eox - ek : 0, y0 = eoy > 0 ? eoy - ek : 0;
        const int nx = (width - x0 + ek - 1) / ek, ny = (height - y0 + ek - 1) / ek;
        r.width = nx;
        r.height = ny;
        r.rgba.assign((size_t)nx * ny * frames * 4, 0);
        for (int f = 0; f < frames; f++)
            for (int gy = 0; gy < ny; gy++)
                for (int gx = 0; gx < nx; gx++) {
                    const int sx = std::clamp(x0 + gx * ek + ek / 2, 0, width - 1);
                    const int sy = std::clamp(y0 + gy * ek + ek / 2, 0, height - 1);
                    const size_t i = im.index(f, sx, sy);
                    if (mask[i] || rgba[i * 4 + 3] < 16) continue;
                    uint8_t * d = &r.rgba[(((size_t)f * ny + gy) * nx + gx) * 4];
                    std::copy(rgba + i * 4, rgba + i * 4 + 4, d);
                }
        r.cell = ek;
        pixel = true;
    } else if (opt.pixel_art && (int64_t)width * height * frames <= 16LL * 1000 * 1000 && build_palette(im, mask, &pal, &q)) {
        GridFinder finder(im, q);
        pixel = finder.find(&grid);
        if (pixel) {
            r.width = grid.nx;
            r.height = grid.ny;
            r.rgba.assign((size_t)grid.nx * grid.ny * frames * 4, 0);
            for (int f = 0; f < frames; f++)
                for (int gy = 0; gy < grid.ny; gy++)
                    for (int gx = 0; gx < grid.nx; gx++) {
                        const int16_t v = finder.sample(grid, f, gx, gy, 0.25);
                        if (v < 0) continue;
                        uint8_t * d = &r.rgba[(((size_t)f * grid.ny + gy) * grid.nx + gx) * 4];
                        d[0] = (uint8_t)pal[v].r; d[1] = (uint8_t)pal[v].g; d[2] = (uint8_t)pal[v].b; d[3] = 255;
                    }
            r.cell = grid.cell;
        }
    }
    // 原图就是一格一像素的小图：颜色少、尺寸小，原样当像素画
    if (opt.pixel_art && !pixel && width <= 256 && height <= 256) {
        std::unordered_map<uint32_t, int> colors;
        bool hard = true;
        for (size_t i = 0; i < (size_t)width * height * frames && colors.size() <= 64; i++) {
            const uint8_t a = rgba[i * 4 + 3];
            if (mask[i] || a < 16) continue;
            hard = hard && a >= 240;
            colors[key(&rgba[i * 4])]++;
        }
        if (hard && !colors.empty() && colors.size() <= 64) { pixel = true; r.cell = 1; }
    }
    r.pixel_art = pixel;
    if (!pixel || r.cell == 1) {
        r.rgba.assign(rgba, rgba + (size_t)width * height * frames * 4);
        for (size_t i = 0; i < mask.size(); i++)
            if (mask[i]) r.rgba[i * 4 + 3] = 0;
            else if (pixel) r.rgba[i * 4 + 3] = 255;
        // 普通图片：紧挨背景、颜色仍接近背景的边缘像素按距离渐隐，去掉抠图后的色边
        if (keyed && !pixel)
            for (int f = 0; f < frames; f++)
                for (int y = 0; y < height; y++)
                    for (int x = 0; x < width; x++) {
                        const size_t i = im.index(f, x, y);
                        if (mask[i]) continue;
                        const bool edge = (x > 0 && mask[i - 1]) || (x + 1 < width && mask[i + 1]) ||
                                          (y > 0 && mask[i - width]) || (y + 1 < height && mask[i + width]);
                        if (!edge) continue;
                        const double d = bg_dist(&rgba[i * 4], bg);
                        if (d >= 2 * bg.tol) continue;
                        const double k = std::clamp((d - bg.tol) / bg.tol, 0.0, 1.0);
                        r.rgba[i * 4 + 3] = (uint8_t)std::lround(r.rgba[i * 4 + 3] * k);
                    }
    }
    if (!crop(&r)) return false;
    if (r.pixel_art) r.svg = to_svg(r);
    *out = std::move(r);
    return true;
}

}  // namespace suzu::input::skin
