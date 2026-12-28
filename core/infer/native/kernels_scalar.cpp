// 不用 SIMD 指令的内核：对照测试的参照，也用于没有 AVX2 或 DotProd 的 CPU。
#include <cmath>
#include <cstring>

#include "infer/native/kernels.h"

namespace suzu::nn {
namespace scalar {

float half_to_float(half h) {
    const uint32_t sign = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023;
    uint32_t bits;
    if (e == 0) {
        const float f = (float)m * 0x1p-24f;
        return sign ? -f : f;
    }
    bits = sign | (e == 31 ? 0x7f800000u : (e + 112) << 23) | (m << 13);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

half float_to_half(float f) {   // 就近舍入到偶数
    uint32_t x;
    std::memcpy(&x, &f, 4);
    const half sign = (half)((x >> 16) & 0x8000);
    x &= 0x7fffffff;
    if (x > 0x7f800000) return sign | 0x7e00;
    if (x >= 0x477ff000) return sign | 0x7c00;
    float a;
    std::memcpy(&a, &x, 4);
    if (x < 0x38800000) return sign | (half)std::nearbyint(a * 0x1p24f);
    const uint32_t r = x + 0xfff + ((x >> 13) & 1);
    return sign | (half)((r - 0x38000000) >> 13);
}

struct V { float f[8]; };
template<class F> V each(F fn) { V r; for (int i = 0; i < 8; i++) r.f[i] = fn(i); return r; }
V set1(float x) { return each([&](int) { return x; }); }
V load(const float * p) { return each([&](int i) { return p[i]; }); }
void store(float * p, V v) { std::memcpy(p, v.f, sizeof v.f); }
V load_half(const half * p) { return each([&](int i) { return half_to_float(p[i]); }); }
void store_half(half * p, V v) { for (int i = 0; i < 8; i++) p[i] = float_to_half(v.f[i]); }
V load_i8(const int8_t * p) { return each([&](int i) { return (float)p[i]; }); }
V add(V a, V b) { return each([&](int i) { return a.f[i] + b.f[i]; }); }
V sub(V a, V b) { return each([&](int i) { return a.f[i] - b.f[i]; }); }
V mul(V a, V b) { return each([&](int i) { return a.f[i] * b.f[i]; }); }
V div(V a, V b) { return each([&](int i) { return a.f[i] / b.f[i]; }); }
V vmax(V a, V b) { return each([&](int i) { return a.f[i] > b.f[i] ? a.f[i] : b.f[i]; }); }
V vmin(V a, V b) { return each([&](int i) { return a.f[i] < b.f[i] ? a.f[i] : b.f[i]; }); }
V fmadd(V a, V b, V c) { return each([&](int i) { return std::fma(a.f[i], b.f[i], c.f[i]); }); }
V fnmadd(V a, V b, V c) { return each([&](int i) { return std::fma(-a.f[i], b.f[i], c.f[i]); }); }
V pow2_bits(V z) {
    return each([&](int i) {
        uint32_t u;
        std::memcpy(&u, &z.f[i], 4);
        u = (u << 23) + 0x3f800000u;
        float r;
        std::memcpy(&r, &u, 4);
        return r;
    });
}
float hsum(V v) {
    return ((v.f[0] + v.f[4]) + (v.f[2] + v.f[6])) + ((v.f[1] + v.f[5]) + (v.f[3] + v.f[7]));
}

#include "infer/native/float_ops.inl"

void quantize(const float * x, int blocks, uint8_t * q, float * d) {
    for (int b = 0; b < blocks; b++, x += kBlock, q += kBlock) {
        float m = 0;
        for (int i = 0; i < kBlock; i++) m = std::fmax(m, std::fabs(x[i]));
        d[b] = half_to_float(float_to_half(m / 127.0f));
        const float id = m != 0 ? 127.0f / m : 0.0f;
        for (int i = 0; i < kBlock; i++) q[i] = (uint8_t)(int8_t)std::nearbyint(x[i] * id);
    }
}

// 八列布局：ggml 重排缓存里沿用的格式，见 kernels_avx2.cpp、kernels_neon.cpp
struct Block8 { half d[8]; int8_t q[8][32]; };

void pack(const Q8Block * const * rows, int blocks, void * group) {
    auto * dst = static_cast<Block8 *>(group);
    for (int b = 0; b < blocks; b++)
        for (int i = 0; i < 8; i++) {
            dst[b].d[i] = rows[i][b].d;
            for (int k = 0; k < 8; k++) std::memcpy(dst[b].q[k] + 4 * i, rows[i][b].q + 4 * k, 4);
        }
}

void matmul(const void * group, int blocks, const uint8_t * q, const float * d, int rows, const float * bias,
            float * out, int out_stride) {
    const auto * w = static_cast<const Block8 *>(group);
    for (int r = 0; r < rows; r++) {
        const auto * a = reinterpret_cast<const int8_t *>(q) + (size_t)r * blocks * kBlock;
        for (int i = 0; i < 8; i++) {
            float acc = 0;
            for (int b = 0; b < blocks; b++) {
                int32_t dot = 0;
                for (int k = 0; k < 8; k++)
                    for (int j = 0; j < 4; j++) dot += w[b].q[k][4 * i + j] * a[b * kBlock + 4 * k + j];
                acc = std::fma((float)dot, half_to_float(w[b].d[i]) * d[r * blocks + b], acc);
            }
            out[r * out_stride + i] = bias ? acc + bias[i] : acc;
        }
    }
}

}  // namespace scalar

const Kernels kScalarKernels = {"scalar", 8, 0, sizeof(scalar::Block8), scalar::pack, scalar::matmul, scalar::quantize,
    scalar::norm, scalar::add_to, scalar::embed, scalar::gelu, scalar::to_half, scalar::attend, scalar::diff, scalar::normalizer};

}  // namespace suzu::nn
