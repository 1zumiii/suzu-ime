// 候选框图片导入（skin/skin_image.cpp）：去背景、像素网格还原、裁边、动图与 SVG
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "skin/skin_image.h"

namespace sk = suzu::input::skin;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

struct Rgb { uint8_t r, g, b; };

// 10×7 的小像素画：0 透明，1 身体，2 眼睛，3 灰色
static const char * kSprite[] = {
    "3.........",
    "33.1111...",
    "..111111..",
    ".11211211.",
    ".11111111.",
    "..1.11.1..",
    "..1.11.1..",
};
static const Rgb kPal[] = {{0, 0, 0}, {203, 123, 93}, {0, 0, 0}, {139, 139, 139}};
static const int kSw = 10, kSh = 7;
static const int kCropW = 9;   // 最右一列是空的，裁边后宽 9 格

static int sprite_at(int x, int y, int shift) {
    const int sx = x - shift;
    if (sx < 0 || sx >= kSw || y < 0 || y >= kSh) return 0;
    const char c = kSprite[y][sx];
    return c == '.' ? 0 : c - '0';
}

// 按非整数倍 scale 放大，格子交界处按覆盖比例混色（模拟缩放截图的接缝），背景上下两种深蓝，底部一条横贯的地面线
static std::vector<uint8_t> render(double scale, int ox, int oy, int W, int H, int shift = 0) {
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            Rgb bg = y < H * 2 / 3 ? Rgb{15, 20, 37} : Rgb{24, 30, 51};
            if (y == H - 8 || y == H - 7) bg = Rgb{42, 48, 67};
            double r = 0, g = 0, b = 0;
            const int ss = 4;
            for (int sy = 0; sy < ss; sy++)
                for (int sx = 0; sx < ss; sx++) {
                    const double fx = (x + (sx + 0.5) / ss - ox) / scale, fy = (y + (sy + 0.5) / ss - oy) / scale;
                    const int v = (fx < 0 || fy < 0) ? 0 : sprite_at((int)fx, (int)fy, shift);
                    const Rgb c = v ? kPal[v] : bg;
                    r += c.r; g += c.g; b += c.b;
                }
            uint8_t * p = &px[((size_t)y * W + x) * 4];
            p[0] = (uint8_t)std::lround(r / (ss * ss));
            p[1] = (uint8_t)std::lround(g / (ss * ss));
            p[2] = (uint8_t)std::lround(b / (ss * ss));
            p[3] = 255;
        }
    return px;
}

static bool same_sprite(const sk::Result & r, int frame, int shift = 0) {
    if (r.width < kCropW || r.height != kSh) return false;
    int ok = 0, total = 0;
    for (int y = 0; y < r.height; y++)
        for (int x = 0; x < r.width; x++) {
            const uint8_t * p = &r.rgba[(((size_t)frame * r.height + y) * r.width + x) * 4];
            const int v = sprite_at(x, y, shift);
            total++;
            if (v == 0) ok += p[3] == 0;
            else ok += p[3] == 255 && std::abs(p[0] - kPal[v].r) < 12 && std::abs(p[1] - kPal[v].g) < 12 && std::abs(p[2] - kPal[v].b) < 12;
        }
    return ok == total;
}

static void test_scaled_pixel_art() {
    for (double scale : {5.8, 4.0, 7.3}) {
        const auto px = render(scale, 23, 17, 120, 90);
        sk::Result r;
        CHECK(sk::process(px.data(), 120, 90, 1, {true, true}, &r));
        CHECK(r.background_removed);
        CHECK(r.pixel_art);
        CHECK(std::fabs(r.cell - scale) < 0.2);
        CHECK(r.width == kCropW && r.height == kSh);
        CHECK(same_sprite(r, 0));
        CHECK(r.svg.find("<svg") == 0 && r.svg.find("fill=\"#cb7b5d\"") != std::string::npos);
        if (!same_sprite(r, 0)) std::printf("  scale %.1f -> %dx%d cell %.2f\n", scale, r.width, r.height, r.cell);
    }
}

static void test_without_pixel_art() {
    const auto px = render(5.8, 23, 17, 120, 90);
    sk::Result r;
    CHECK(sk::process(px.data(), 120, 90, 1, {true, false}, &r));
    CHECK(!r.pixel_art && r.svg.empty());
    // 裁到图形：约 9×5.8 宽、7×5.8 高，地面线与背景都去掉了
    CHECK(r.width >= 50 && r.width <= 55 && r.height >= 39 && r.height <= 43);
    // 不去背景：保持原尺寸，不透明
    sk::Result keep;
    CHECK(sk::process(px.data(), 120, 90, 1, {false, false}, &keep));
    CHECK(keep.width == 120 && keep.height == 90 && keep.rgba[3] == 255 && !keep.background_removed);
}

static void test_native_pixel_art() {
    // 原图就是一格一像素、四周透明
    std::vector<uint8_t> px((size_t)14 * 9 * 4, 0);
    for (int y = 0; y < kSh; y++)
        for (int x = 0; x < kSw; x++) {
            const int v = sprite_at(x, y, 0);
            if (!v) continue;
            uint8_t * p = &px[((size_t)(y + 1) * 14 + x + 2) * 4];
            p[0] = kPal[v].r; p[1] = kPal[v].g; p[2] = kPal[v].b; p[3] = 255;
        }
    sk::Result r;
    CHECK(sk::process(px.data(), 14, 9, 1, {true, true}, &r));
    CHECK(r.pixel_art && r.cell == 1);
    CHECK(same_sprite(r, 0));
    CHECK(!r.background_removed);
}

static void test_photo_is_not_pixel_art() {
    // 平滑渐变：颜色多、没有网格
    const int W = 96, H = 64;
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t * p = &px[((size_t)y * W + x) * 4];
            p[0] = (uint8_t)(x * 255 / W); p[1] = (uint8_t)(y * 255 / H); p[2] = (uint8_t)((x * y) % 256); p[3] = 255;
        }
    sk::Result r;
    CHECK(sk::process(px.data(), W, H, 1, {false, true}, &r));
    CHECK(!r.pixel_art && r.width == W && r.height == H);
}

static void test_animation_shares_grid() {
    // 两帧：第二帧整体右移一格，网格与裁边对所有帧一致
    const int W = 130, H = 90;
    auto a = render(5.8, 23, 17, W, H, 0), b = render(5.8, 23, 17, W, H, 1);
    a.insert(a.end(), b.begin(), b.end());
    sk::Result r;
    CHECK(sk::process(a.data(), W, H, 2, {true, true}, &r));
    CHECK(r.frames == 2 && r.pixel_art);
    CHECK(r.width == kCropW + 1 && r.height == kSh);
    CHECK(same_sprite(r, 0, 0));
    CHECK(same_sprite(r, 1, 1));
}

// 渐变色多的长条像素画（每行一种颜色），按 4 倍最近邻放大、左边裁掉 2 像素：靠精确格线识别，还原成原尺寸
static void test_exact_gradient_strip() {
    const int gw = 50, gh = 12, k = 4, cut = 2;
    const int w = gw * k - cut, h = gh * k;
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int cx = (x + cut) / k, cy = y / k;
            uint8_t * p = &px[((size_t)y * w + x) * 4];
            const bool star = (cx * 7 + cy * 3) % 13 == 0;
            p[0] = star ? 250 : (uint8_t)(20 + cy * 6);
            p[1] = star ? 240 : 20;
            p[2] = star ? 200 : (uint8_t)(60 + cy * 5);
            p[3] = 255;
        }
    sk::Result r;
    CHECK(sk::process(px.data(), w, h, 1, {false, true}, &r));
    CHECK(r.pixel_art && r.cell == k && r.width == gw && r.height == gh);
    CHECK(r.rgba.size() == (size_t)gw * gh * 4 && r.rgba[((size_t)5 * gw + 10) * 4] == (uint8_t)(20 + 5 * 6));
}

static void test_limits() {
    std::vector<uint8_t> px(16, 0);
    sk::Result r;
    CHECK(!sk::process(px.data(), 2, 2, 1, {true, true}, &r));      // 全透明
    CHECK(!sk::process(px.data(), 0, 2, 1, {}, &r));
    CHECK(!sk::process(px.data(), 9000, 1, 1, {}, &r));               // 超出最长边
    CHECK(!sk::process(nullptr, 2, 2, 1, {}, &r));
}

int main() {
    test_scaled_pixel_art();
    test_without_pixel_art();
    test_native_pixel_art();
    test_photo_is_not_pixel_art();
    test_animation_shares_grid();
    test_exact_gradient_strip();
    test_limits();
    std::printf("%s\n", g_fail ? "FAILED" : "ALL OK");
    return g_fail ? 1 : 0;
}
