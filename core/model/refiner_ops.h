// 精排推理引擎的跨平台辅助数学算子（标量参考实现与 arm64 NEON 加速实现，AVX2 见 refiner_ops_x86.h）。
// 矩阵乘、激活量化、词嵌入与归一化由 best_kernels() 提供，本文件只覆盖其余逐元素与小向量运算。
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "infer/native/kernels.h"
#include "infer/native/suzuw.h"

#if defined(__aarch64__) && defined(__ARM_FEATURE_DOTPROD)
#include <arm_neon.h>
#define SUZU_REFINER_HAS_NEON 1
#else
#define SUZU_REFINER_HAS_NEON 0
#endif

namespace suzu::refiner_ops {

constexpr int kHeadDim = 64;

inline nn::half f32_to_fp16(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const nn::half sign = static_cast<nn::half>((x >> 16) & 0x8000u);
    x &= 0x7fffffffu;
    if (x > 0x7f800000u) return static_cast<nn::half>(sign | 0x7e00u);
    if (x >= 0x477ff000u) return static_cast<nn::half>(sign | 0x7c00u);
    float a = 0.0f;
    std::memcpy(&a, &x, sizeof a);
    if (x < 0x38800000u) {
        return static_cast<nn::half>(sign | static_cast<nn::half>(std::nearbyint(a * 0x1p24f)));
    }
    const uint32_t r = x + 0xfffu + ((x >> 13) & 1u);
    return static_cast<nn::half>(sign | static_cast<nn::half>((r - 0x38000000u) >> 13));
}

inline float fp16_to_f32(nn::half h) {
#if SUZU_REFINER_HAS_NEON
    return vgetq_lane_f32(vcvt_f32_f16(vreinterpret_f16_u16(vdup_n_u16(h))), 0);
#else
    return nn::Suzuw::fp16_to_f32(h);
#endif
}

inline void quantize_row_q8(const float * row, int cols, nn::Q8Block * dst) {
    const int blocks = cols / nn::kBlock;
    for (int b = 0; b < blocks; ++b) {
        const float * r = row + static_cast<size_t>(b) * nn::kBlock;
        float peak = 0.0f;
        for (int j = 0; j < nn::kBlock; ++j) peak = std::max(peak, std::fabs(r[j]));
        const nn::half dh = peak > 0.0f ? f32_to_fp16(peak / 127.0f) : 0;
        dst[b].d = dh;
        const float s = fp16_to_f32(dh);
        const float inv = s > 0.0f ? 1.0f / s : 0.0f;
        for (int j = 0; j < nn::kBlock; ++j) {
            const int v = static_cast<int>(std::nearbyint(r[j] * inv));
            dst[b].q[j] = static_cast<int8_t>(std::clamp(v, -128, 127));
        }
    }
}

inline float fast_exp_scalar(float x) {
    x = std::clamp(x, -87.0f, 88.0f);
    constexpr float r = 0x1.8p23f;
    const float z = std::fma(x, 0x1.715476p+0f, r);
    const float n = z - r;
    const float b = std::fma(-n, 0x1.7f7d1cp-20f, std::fma(-n, 0x1.62e4p-1f, x));
    uint32_t zi = 0;
    std::memcpy(&zi, &z, sizeof zi);
    const uint32_t ki = (zi << 23) + 0x3f800000u;
    float k = 0.0f;
    std::memcpy(&k, &ki, sizeof k);
    const float u = b * b;
    const float p = std::fma(std::fma(0x1.0e4020p-7f, b, 0x1.573e2ep-5f), u,
                             std::fma(0x1.555e66p-3f, b, 0x1.fffdb6p-2f));
    const float j = std::fma(p, u, 0x1.ffffecp-1f * b);
    return std::fma(j, k, k);
}

inline float sigmoid_scalar(float x) {
    return 1.0f / (1.0f + fast_exp_scalar(-x));
}

struct ScalarOps {
    static inline void readout_pair(float * r, float * o, const float * S, const float * k,
                                    const float * q, float a, float b) {
        readout(r, S, k, a);
        readout(o, S, q, b);
    }

    static inline float dot(const float * a, const float * b, int n) {
        float s[4][4] = {};
        int i = 0;
        for (; i + 16 <= n; i += 16) {
            for (int z = 0; z < 4; ++z) {
                for (int j = 0; j < 4; ++j) {
                    s[z][j] = std::fma(a[i + 4 * z + j], b[i + 4 * z + j], s[z][j]);
                }
            }
        }
        float v[4];
        for (int j = 0; j < 4; ++j) v[j] = (s[0][j] + s[1][j]) + (s[2][j] + s[3][j]);
        float total = (v[0] + v[1]) + (v[2] + v[3]);
        for (; i < n; ++i) total = std::fma(a[i], b[i], total);
        return total;
    }

    static inline void axpy(float * y, const float * x, float a, int n) {
        for (int i = 0; i < n; ++i) y[i] = std::fma(x[i], a, y[i]);
    }

    static inline void rms_norm(const float * x, const float * w, int n, float eps, float * out) {
        const float inv = 1.0f / std::sqrt(dot(x, x, n) / static_cast<float>(n) + eps);
        if (w) {
            for (int i = 0; i < n; ++i) out[i] = (x[i] * inv) * w[i];
        } else {
            for (int i = 0; i < n; ++i) out[i] = x[i] * inv;
        }
    }

    static inline void conv_silu(const float * const * src, const float * const * w, int taps,
                                 const float * bias, int n, float * dst) {
        for (int d = 0; d < n; ++d) {
            float u = bias[d];
            for (int a = 0; a < taps; ++a) u = std::fma(w[a][d], src[a][d], u);
            dst[d] = u / (1.0f + fast_exp_scalar(-u));
        }
    }

    static inline void silu_mul(const float * gate, const float * up, int n, float * out) {
        for (int i = 0; i < n; ++i) {
            const float g = gate[i];
            out[i] = (g / (1.0f + fast_exp_scalar(-g))) * up[i];
        }
    }

    static inline void mul_silu_inplace(float * y, const float * g, int n) {
        for (int i = 0; i < n; ++i) {
            const float gv = g[i];
            y[i] *= gv / (1.0f + fast_exp_scalar(-gv));
        }
    }

    static inline void readout(float * y, const float * S, const float * x, float a) {
        for (int d = 0; d < kHeadDim; ++d) {
            const float g = a * x[d];
            const float * row = S + static_cast<size_t>(d) * kHeadDim;
            for (int c = 0; c < kHeadDim; ++c) y[c] = std::fma(row[c], g, y[c]);
        }
    }

    static inline void fold_rank1(float * S, const float * k, const float * r, float decay) {
        for (int d = 0; d < kHeadDim; ++d) {
            float * row = S + static_cast<size_t>(d) * kHeadDim;
            const float kd = k[d];
            for (int e = 0; e < kHeadDim; ++e) row[e] = std::fma(r[e], kd, row[e] * decay);
        }
    }

    static inline void expand_tile(const float * z, const float * g1_t, const float * g2, float beta, float * out16) {
        alignas(64) float h[256];
        for (int k = 0; k < 256; ++k) {
            float u = g1_t[0 * 256 + k] * z[0];
            for (int q = 1; q < 8; ++q) u = std::fma(g1_t[q * 256 + k], z[q], u);
            h[k] = u / (1.0f + fast_exp_scalar(-beta * u));
        }
        for (int m = 0; m < 16; ++m) {
            float acc[4] = {};
            const float * r = g2 + static_cast<size_t>(m) * 256;
            for (int k = 0; k < 256; k += 4) {
                for (int j = 0; j < 4; ++j) acc[j] = std::fma(r[k + j], h[k + j], acc[j]);
            }
            out16[m] = (acc[0] + acc[1]) + (acc[2] + acc[3]);
        }
    }
};

#if SUZU_REFINER_HAS_NEON
struct NeonOps {
    // 两个向量共用同一行权重，保留每个输出原来的 FMA 顺序。
    static inline void readout_pair(float * r, float * o, const float * S, const float * k,
                                    const float * q, float a, float b) {
        for (int c = 0; c < kHeadDim; c += 16) {
            float32x4_t u[4], v[4];
            for (int j = 0; j < 4; ++j) {
                u[j] = vld1q_f32(r + c + 4 * j);
                v[j] = vld1q_f32(o + c + 4 * j);
            }
            for (int d = 0; d < kHeadDim; ++d) {
                const float x = a * k[d], y = b * q[d];
                for (int j = 0; j < 4; ++j) {
                    const auto w = vld1q_f32(S + d * kHeadDim + c + 4 * j);
                    u[j] = vfmaq_n_f32(u[j], w, x);
                    v[j] = vfmaq_n_f32(v[j], w, y);
                }
            }
            for (int j = 0; j < 4; ++j) {
                vst1q_f32(r + c + 4 * j, u[j]);
                vst1q_f32(o + c + 4 * j, v[j]);
            }
        }
    }

    static inline float32x4_t vexp4(float32x4_t x) {
        x = vminq_f32(vmaxq_f32(x, vdupq_n_f32(-87.0f)), vdupq_n_f32(88.0f));
        const float32x4_t r = vdupq_n_f32(0x1.8p23f);
        const float32x4_t z = vfmaq_f32(r, x, vdupq_n_f32(0x1.715476p+0f));
        const float32x4_t n = vsubq_f32(z, r);
        const float32x4_t b = vfmsq_f32(vfmsq_f32(x, n, vdupq_n_f32(0x1.62e4p-1f)), n, vdupq_n_f32(0x1.7f7d1cp-20f));
        const float32x4_t k = vreinterpretq_f32_u32(
            vaddq_u32(vshlq_n_u32(vreinterpretq_u32_f32(z), 23), vdupq_n_u32(0x3f800000u)));
        const float32x4_t u = vmulq_f32(b, b);
        const float32x4_t p = vfmaq_f32(
            vfmaq_f32(vdupq_n_f32(0x1.fffdb6p-2f), b, vdupq_n_f32(0x1.555e66p-3f)), u,
            vfmaq_f32(vdupq_n_f32(0x1.573e2ep-5f), b, vdupq_n_f32(0x1.0e4020p-7f)));
        return vfmaq_f32(k, vfmaq_f32(vmulq_f32(vdupq_n_f32(0x1.ffffecp-1f), b), p, u), k);
    }

    static inline float32x4_t vsilu(float32x4_t x) {
        return vdivq_f32(x, vaddq_f32(vdupq_n_f32(1.0f), vexp4(vnegq_f32(x))));
    }

    static inline float dot(const float * a, const float * b, int n) {
        float32x4_t s0 = vdupq_n_f32(0), s1 = s0, s2 = s0, s3 = s0;
        int i = 0;
        for (; i + 16 <= n; i += 16) {
            s0 = vfmaq_f32(s0, vld1q_f32(a + i), vld1q_f32(b + i));
            s1 = vfmaq_f32(s1, vld1q_f32(a + i + 4), vld1q_f32(b + i + 4));
            s2 = vfmaq_f32(s2, vld1q_f32(a + i + 8), vld1q_f32(b + i + 8));
            s3 = vfmaq_f32(s3, vld1q_f32(a + i + 12), vld1q_f32(b + i + 12));
        }
        float total = vaddvq_f32(vaddq_f32(vaddq_f32(s0, s1), vaddq_f32(s2, s3)));
        for (; i < n; ++i) total = std::fma(a[i], b[i], total);
        return total;
    }

    static inline void axpy(float * y, const float * x, float a, int n) {
        for (int i = 0; i < n; i += 4) vst1q_f32(y + i, vfmaq_n_f32(vld1q_f32(y + i), vld1q_f32(x + i), a));
    }

    static inline void rms_norm(const float * x, const float * w, int n, float eps, float * out) {
        const float inv = 1.0f / std::sqrt(dot(x, x, n) / static_cast<float>(n) + eps);
        const float32x4_t iv = vdupq_n_f32(inv);
        if (w) {
            for (int i = 0; i < n; i += 4) vst1q_f32(out + i, vmulq_f32(vmulq_f32(vld1q_f32(x + i), iv), vld1q_f32(w + i)));
        } else {
            for (int i = 0; i < n; i += 4) vst1q_f32(out + i, vmulq_f32(vld1q_f32(x + i), iv));
        }
    }

    static inline void conv_silu(const float * const * src, const float * const * w, int taps,
                                 const float * bias, int n, float * dst) {
        for (int d = 0; d < n; d += 4) {
            float32x4_t u = vld1q_f32(bias + d);
            for (int a = 0; a < taps; ++a) u = vfmaq_f32(u, vld1q_f32(w[a] + d), vld1q_f32(src[a] + d));
            vst1q_f32(dst + d, vsilu(u));
        }
    }

    static inline void silu_mul(const float * gate, const float * up, int n, float * out) {
        for (int i = 0; i < n; i += 4) vst1q_f32(out + i, vmulq_f32(vsilu(vld1q_f32(gate + i)), vld1q_f32(up + i)));
    }

    static inline void mul_silu_inplace(float * y, const float * g, int n) {
        for (int i = 0; i < n; i += 4) vst1q_f32(y + i, vmulq_f32(vld1q_f32(y + i), vsilu(vld1q_f32(g + i))));
    }

    static inline void fold_rank1(float * S, const float * k, const float * r, float decay) {
        for (int d = 0; d < kHeadDim; ++d) {
            float * row = S + static_cast<size_t>(d) * kHeadDim;
            const float kd = k[d];
            for (int e = 0; e < kHeadDim; e += 4) {
                vst1q_f32(row + e, vfmaq_n_f32(vmulq_n_f32(vld1q_f32(row + e), decay), vld1q_f32(r + e), kd));
            }
        }
    }

    static inline void expand_tile(const float * z, const float * g1_t, const float * g2, float beta, float * out16) {
        alignas(64) float h[256];
        const float32x4_t z0 = vdupq_n_f32(z[0]), z1 = vdupq_n_f32(z[1]);
        const float32x4_t z2 = vdupq_n_f32(z[2]), z3 = vdupq_n_f32(z[3]);
        const float32x4_t z4 = vdupq_n_f32(z[4]), z5 = vdupq_n_f32(z[5]);
        const float32x4_t z6 = vdupq_n_f32(z[6]), z7 = vdupq_n_f32(z[7]);
        const float32x4_t nb = vdupq_n_f32(-beta);
        const float32x4_t one = vdupq_n_f32(1.0f);
        for (int k = 0; k < 256; k += 4) {
            float32x4_t u = vmulq_f32(vld1q_f32(g1_t + 0 * 256 + k), z0);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 1 * 256 + k), z1);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 2 * 256 + k), z2);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 3 * 256 + k), z3);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 4 * 256 + k), z4);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 5 * 256 + k), z5);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 6 * 256 + k), z6);
            u = vfmaq_f32(u, vld1q_f32(g1_t + 7 * 256 + k), z7);
            vst1q_f32(h + k, vdivq_f32(u, vaddq_f32(one, vexp4(vmulq_f32(nb, u)))));
        }
        for (int m = 0; m < 16; m += 4) {
            const float * r0 = g2 + static_cast<size_t>(m + 0) * 256;
            const float * r1 = g2 + static_cast<size_t>(m + 1) * 256;
            const float * r2 = g2 + static_cast<size_t>(m + 2) * 256;
            const float * r3 = g2 + static_cast<size_t>(m + 3) * 256;
            float32x4_t s0 = vdupq_n_f32(0), s1 = s0, s2 = s0, s3 = s0;
            for (int k = 0; k < 256; k += 4) {
                const float32x4_t hv = vld1q_f32(h + k);
                s0 = vfmaq_f32(s0, vld1q_f32(r0 + k), hv);
                s1 = vfmaq_f32(s1, vld1q_f32(r1 + k), hv);
                s2 = vfmaq_f32(s2, vld1q_f32(r2 + k), hv);
                s3 = vfmaq_f32(s3, vld1q_f32(r3 + k), hv);
            }
            out16[m + 0] = vaddvq_f32(s0);
            out16[m + 1] = vaddvq_f32(s1);
            out16[m + 2] = vaddvq_f32(s2);
            out16[m + 3] = vaddvq_f32(s3);
        }
    }
};
#endif

inline bool use_neon_aux(const nn::Kernels & k) {
#if SUZU_REFINER_HAS_NEON
    return std::strcmp(k.name, "scalar") != 0;
#else
    (void)k;
    return false;
#endif
}

inline void decode_code8(const nn::Suzuw::TensorView & view, size_t elem_offset, float * z8) {
    if (view.dtype == nn::Suzuw::DType::kFp16) {
        for (int q = 0; q < 8; ++q) {
            uint16_t h = 0;
            std::memcpy(&h, view.data + (elem_offset + static_cast<size_t>(q)) * 2, 2);
            z8[q] = fp16_to_f32(h);
        }
        return;
    }
    const size_t grp = elem_offset / nn::Suzuw::kGroupSize;
    uint16_t sh = 0;
    std::memcpy(&sh, view.scales() + grp * 2, 2);
    const float sc = fp16_to_f32(sh);
    if (view.dtype == nn::Suzuw::DType::kQ8G128) {
        const auto * qp = reinterpret_cast<const int8_t *>(view.quantized()) + elem_offset;
        for (int q = 0; q < 8; ++q) z8[q] = static_cast<float>(qp[q]) * sc;
        return;
    }
    const uint8_t * qp = view.quantized() + elem_offset / 2;
    for (int j = 0; j < 4; ++j) {
        const uint8_t b = qp[j];
        const int8_t lo = static_cast<int8_t>((b & 0x0Fu) << 4) >> 4;
        const int8_t hi = static_cast<int8_t>(b) >> 4;
        z8[2 * j] = static_cast<float>(lo) * sc;
        z8[2 * j + 1] = static_cast<float>(hi) * sc;
    }
}

template<class Ops>
inline void expand_block_4rows(const nn::Suzuw::TensorView & codes,
                               const float * g1_t, const float * g2, float beta,
                               int r, int in_dim, float * out_4rows) {
    const int blocks_c = in_dim / 4;
    const size_t row_base = static_cast<size_t>(r) * static_cast<size_t>(blocks_c) * 8;
    float z[8];
    float v[16];
    for (int c = 0; c < blocks_c; ++c) {
        decode_code8(codes, row_base + static_cast<size_t>(c) * 8, z);
        Ops::expand_tile(z, g1_t, g2, beta, v);
        for (int a = 0; a < 4; ++a) {
            float * dst = out_4rows + static_cast<size_t>(a) * in_dim + c * 4;
            dst[0] = v[4 * a + 0];
            dst[1] = v[4 * a + 1];
            dst[2] = v[4 * a + 2];
            dst[3] = v[4 * a + 3];
        }
    }
}

}  // namespace suzu::refiner_ops
