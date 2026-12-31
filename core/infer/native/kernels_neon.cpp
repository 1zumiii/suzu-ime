// arm64 内核。DotProd 沿用早期八列重排，I8MM 用独立的缓存布局。
// 分块方式参考 ik_llama.cpp（MIT，cbccaf35，iqk_gemm_legacy_quants.cpp）。
#if defined(__aarch64__) && defined(__ARM_FEATURE_DOTPROD)

#include <arm_neon.h>
#include <cmath>
#include <cstring>

#include "infer/native/kernels.h"

namespace suzu::nn {
namespace neon {

struct V { float32x4_t a, b; };
inline V set1(float x) { return {vdupq_n_f32(x), vdupq_n_f32(x)}; }
inline V load(const float * p) { return {vld1q_f32(p), vld1q_f32(p + 4)}; }
inline void store(float * p, V v) { vst1q_f32(p, v.a); vst1q_f32(p + 4, v.b); }
inline V load_half(const half * p) {
    const float16x8_t h = vreinterpretq_f16_u16(vld1q_u16(p));
    return {vcvt_f32_f16(vget_low_f16(h)), vcvt_high_f32_f16(h)};
}
inline void store_half(half * p, V v) {
    vst1q_u16(p, vreinterpretq_u16_f16(vcvt_high_f16_f32(vcvt_f16_f32(v.a), v.b)));
}
inline V load_i8(const int8_t * p) {
    const int16x8_t w = vmovl_s8(vld1_s8(p));
    return {vcvtq_f32_s32(vmovl_s16(vget_low_s16(w))), vcvtq_f32_s32(vmovl_high_s16(w))};
}
inline V add(V x, V y) { return {vaddq_f32(x.a, y.a), vaddq_f32(x.b, y.b)}; }
inline V sub(V x, V y) { return {vsubq_f32(x.a, y.a), vsubq_f32(x.b, y.b)}; }
inline V mul(V x, V y) { return {vmulq_f32(x.a, y.a), vmulq_f32(x.b, y.b)}; }
inline V div(V x, V y) { return {vdivq_f32(x.a, y.a), vdivq_f32(x.b, y.b)}; }
inline V vmax(V x, V y) { return {vmaxq_f32(x.a, y.a), vmaxq_f32(x.b, y.b)}; }
inline V vmin(V x, V y) { return {vminq_f32(x.a, y.a), vminq_f32(x.b, y.b)}; }
inline V fmadd(V x, V y, V z) { return {vfmaq_f32(z.a, x.a, y.a), vfmaq_f32(z.b, x.b, y.b)}; }
inline V fnmadd(V x, V y, V z) { return {vfmsq_f32(z.a, x.a, y.a), vfmsq_f32(z.b, x.b, y.b)}; }
inline V pow2_bits(V z) {
    const uint32x4_t one = vdupq_n_u32(0x3f800000);
    return {vreinterpretq_f32_u32(vaddq_u32(vshlq_n_u32(vreinterpretq_u32_f32(z.a), 23), one)),
            vreinterpretq_f32_u32(vaddq_u32(vshlq_n_u32(vreinterpretq_u32_f32(z.b), 23), one))};
}
inline float hsum(V v) {
    const float32x4_t s = vaddq_f32(v.a, v.b);
    return vaddv_f32(vadd_f32(vget_low_f32(s), vget_high_f32(s)));
}
inline float half_to_float(half h) { return vgetq_lane_f32(vcvt_f32_f16(vreinterpret_f16_u16(vdup_n_u16(h))), 0); }
inline float round_to_half(float f) { return vgetq_lane_f32(vcvt_f32_f16(vcvt_f16_f32(vdupq_n_f32(f))), 0); }

#include "infer/native/float_ops.inl"

static void quantize(const float * x, int blocks, uint8_t * q, float * d) {
    for (int b = 0; b < blocks; b++, x += kBlock, q += kBlock) {
        float32x4_t v[8], m = vdupq_n_f32(0);
        for (int i = 0; i < 8; i++) { v[i] = vld1q_f32(x + 4 * i); m = vmaxq_f32(m, vabsq_f32(v[i])); }
        const float peak = vmaxvq_f32(m);
        d[b] = round_to_half(peak / 127.0f);
        const float id = peak != 0 ? 127.0f / peak : 0.0f;
        int16x8_t w[4];
        for (int i = 0; i < 4; i++)
            w[i] = vcombine_s16(vqmovn_s32(vcvtnq_s32_f32(vmulq_n_f32(v[2 * i], id))),
                                vqmovn_s32(vcvtnq_s32_f32(vmulq_n_f32(v[2 * i + 1], id))));
        auto * p = reinterpret_cast<int8_t *>(q);
        vst1q_s8(p, vcombine_s8(vqmovn_s16(w[0]), vqmovn_s16(w[1])));
        vst1q_s8(p + 16, vcombine_s8(vqmovn_s16(w[2]), vqmovn_s16(w[3])));
    }
}

struct Block8 { half d[8]; int8_t q[8][32]; };

static void pack(const Q8Block * const * rows, int blocks, void * group) {
    auto * dst = static_cast<Block8 *>(group);
    for (int b = 0; b < blocks; b++)
        for (int i = 0; i < 8; i++) {
            dst[b].d[i] = rows[i][b].d;
            for (int k = 0; k < 8; k++) std::memcpy(dst[b].q[k] + 4 * i, rows[i][b].q + 4 * k, 4);
        }
}

template<int R, int Lane>
static inline void step(const Block8 & w, int half_block, const int8x16_t * a, int32x4_t (*dot)[2]) {
    const int8x16_t lo = vld1q_s8(w.q[4 * half_block + Lane]), hi = vld1q_s8(w.q[4 * half_block + Lane] + 16);
    for (int r = 0; r < R; r++) {
        dot[r][0] = vdotq_laneq_s32(dot[r][0], lo, a[r], Lane);
        dot[r][1] = vdotq_laneq_s32(dot[r][1], hi, a[r], Lane);
    }
}

template<int R>
static void tile(const Block8 * w, int blocks, const uint8_t * q, const float * d, const float * bias, float * out, int stride) {
    float32x4_t acc[R][2];
    for (auto & x : acc) x[0] = x[1] = vdupq_n_f32(0);
    for (int b = 0; b < blocks; b++) {
        int32x4_t dot[R][2];
        for (auto & x : dot) x[0] = x[1] = vdupq_n_s32(0);
        for (int h = 0; h < 2; h++) {
            int8x16_t a[R];
            for (int r = 0; r < R; r++) a[r] = vld1q_s8(reinterpret_cast<const int8_t *>(q) + ((size_t)r * blocks + b) * kBlock + 16 * h);
            step<R, 0>(w[b], h, a, dot);
            step<R, 1>(w[b], h, a, dot);
            step<R, 2>(w[b], h, a, dot);
            step<R, 3>(w[b], h, a, dot);
        }
        const V dw = load_half(w[b].d);
        for (int r = 0; r < R; r++) {
            const float s = d[r * blocks + b];
            acc[r][0] = vfmaq_f32(acc[r][0], vcvtq_f32_s32(dot[r][0]), vmulq_n_f32(dw.a, s));
            acc[r][1] = vfmaq_f32(acc[r][1], vcvtq_f32_s32(dot[r][1]), vmulq_n_f32(dw.b, s));
        }
    }
    for (int r = 0; r < R; r++) {
        V v = {acc[r][0], acc[r][1]};
        store(out + r * stride, bias ? add(v, load(bias)) : v);
    }
}

static void matmul(const void * group, int blocks, const uint8_t * q, const float * d, int rows, const float * bias,
                   float * out, int stride) {
    const auto * w = static_cast<const Block8 *>(group);
    while (rows > 0) {
        const int n = rows < 4 ? rows : 4;
        switch (n) {
            case 1: tile<1>(w, blocks, q, d, bias, out, stride); break;
            case 2: tile<2>(w, blocks, q, d, bias, out, stride); break;
            case 3: tile<3>(w, blocks, q, d, bias, out, stride); break;
            default: tile<4>(w, blocks, q, d, bias, out, stride); break;
        }
        rows -= n; q += (size_t)n * blocks * kBlock; d += n * blocks; out += n * stride;
    }
}

#if defined(__ANDROID__) && defined(__ARM_FEATURE_MATMUL_INT8) && !defined(SUZU_VULKAN)
#define SUZU_NEON_I8MM 1
// 每次取两行激活与两列权重，按 8 字节交错。缩放和累加仍按原来的 32 个元素一组。
struct MatrixBlock { half d[8]; int8_t q[4][4][16]; };

static void pack_matrix(const Q8Block * const * rows, int blocks, void * group) {
    auto * dst = static_cast<MatrixBlock *>(group);
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < 8; ++i) {
            dst[b].d[i] = rows[i][b].d;
            for (int k = 0; k < 4; ++k)
                std::memcpy(dst[b].q[k][i / 2] + 8 * (i % 2), rows[i][b].q + k * 8, 8);
        }
    }
}

template<int R>
static inline void matrix_tile(const MatrixBlock * w, int blocks, const int8_t * q, const float * d,
                               const float * bias, float * out, int stride) {
    float32x4_t acc[R][2] = {};
    for (int b = 0; b < blocks; ++b) {
        int32x4_t dot[(R + 1) / 2][4] = {};
        for (int k = 0; k < 4; k += 2) {
            for (int r = 0; r < R; r += 2) {
                const int8_t * p = q + (r * blocks + b) * kBlock + 8 * k;
                const auto x = vreinterpretq_s64_s8(vld1q_s8(p));
                const auto y = r + 1 < R ? vreinterpretq_s64_s8(vld1q_s8(p + blocks * kBlock)) : x;
                const auto lo = vreinterpretq_s8_s64(vzip1q_s64(x, y));
                const auto hi = vreinterpretq_s8_s64(vzip2q_s64(x, y));
                for (int j = 0; j < 4; ++j) {
                    dot[r / 2][j] = vmmlaq_s32(dot[r / 2][j], lo, vld1q_s8(w[b].q[k][j]));
                    dot[r / 2][j] = vmmlaq_s32(dot[r / 2][j], hi, vld1q_s8(w[b].q[k + 1][j]));
                }
            }
        }
        const V dw = load_half(w[b].d);
        for (int r = 0; r < R; ++r) {
            for (int j = 0; j < 2; ++j) {
                const auto x = vreinterpretq_s64_s32(dot[r / 2][2 * j]);
                const auto y = vreinterpretq_s64_s32(dot[r / 2][2 * j + 1]);
                const auto v = vreinterpretq_s32_s64(r % 2 ? vuzp2q_s64(x, y) : vuzp1q_s64(x, y));
                acc[r][j] = vfmaq_f32(acc[r][j], vcvtq_f32_s32(v),
                                      vmulq_n_f32(j ? dw.b : dw.a, d[r * blocks + b]));
            }
        }
    }
    for (int r = 0; r < R; ++r) {
        V v = {acc[r][0], acc[r][1]};
        store(out + r * stride, bias ? add(v, load(bias)) : v);
    }
}

static void matrix_mul(const void * group, int blocks, const uint8_t * q, const float * d, int rows,
                       const float * bias, float * out, int stride) {
    const auto * w = static_cast<const MatrixBlock *>(group);
    auto * a = reinterpret_cast<const int8_t *>(q);
    while (rows > 0) {
        const int n = rows < 4 ? rows : 4;
        switch (n) {
            case 1: matrix_tile<1>(w, blocks, a, d, bias, out, stride); break;
            case 2: matrix_tile<2>(w, blocks, a, d, bias, out, stride); break;
            case 3: matrix_tile<3>(w, blocks, a, d, bias, out, stride); break;
            default: matrix_tile<4>(w, blocks, a, d, bias, out, stride); break;
        }
        rows -= n; a += n * blocks * kBlock; d += n * blocks; out += n * stride;
    }
}
#endif

}  // namespace neon

const Kernels kNeonKernels = {"neon", 8, 0, sizeof(neon::Block8), neon::pack, neon::matmul, neon::quantize, neon::norm,
    neon::add_to, neon::embed, neon::gelu, neon::to_half, neon::attend, neon::diff, neon::normalizer};

const Kernels * find_kernels(const char * name) {
#ifdef SUZU_NEON_I8MM
    // 同样大小的两种布局不能共用磁盘缓存。
    static const Kernels matrix = {"i8mm", 8, 1 << 22, sizeof(neon::MatrixBlock),
        neon::pack_matrix, neon::matrix_mul, neon::quantize, neon::norm,
        neon::add_to, neon::embed, neon::gelu, neon::to_half, neon::attend, neon::diff, neon::normalizer};
    if (!std::strcmp(name, "i8mm")) return &matrix;
#endif
    if (!std::strcmp(name, "neon")) return &kNeonKernels;
    return std::strcmp(name, "scalar") ? nullptr : &kScalarKernels;
}

}  // namespace suzu::nn
#endif
