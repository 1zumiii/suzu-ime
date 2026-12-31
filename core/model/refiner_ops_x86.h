// 精排辅助算子的 AVX2 写法。累加的分组与先后和 ScalarOps 一致，结果逐位相同。
// 指令集用函数级 target 打开，编译选项不必带 -mavx2；运行时由 use_avx2_aux 决定是否选用。
#pragma once

#include "model/refiner_ops.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define SUZU_REFINER_HAS_AVX2 1
#if defined(__clang__) || defined(__GNUC__)
#define SUZU_AVX2 __attribute__((target("avx2,fma")))
#else   // cl.exe 不需要声明指令集
#define SUZU_AVX2
#endif

namespace suzu::refiner_ops {

struct Avx2Ops {
    using V = __m256;

    SUZU_AVX2 static inline V vexp(V x) {
        x = _mm256_min_ps(_mm256_max_ps(x, _mm256_set1_ps(-87.0f)), _mm256_set1_ps(88.0f));
        const V r = _mm256_set1_ps(0x1.8p23f);
        const V z = _mm256_fmadd_ps(x, _mm256_set1_ps(0x1.715476p+0f), r);
        const V n = _mm256_sub_ps(z, r);
        const V b = _mm256_fnmadd_ps(n, _mm256_set1_ps(0x1.7f7d1cp-20f),
                                     _mm256_fnmadd_ps(n, _mm256_set1_ps(0x1.62e4p-1f), x));
        const V k = _mm256_castsi256_ps(
            _mm256_add_epi32(_mm256_slli_epi32(_mm256_castps_si256(z), 23), _mm256_set1_epi32(0x3f800000)));
        const V u = _mm256_mul_ps(b, b);
        const V p = _mm256_fmadd_ps(
            _mm256_fmadd_ps(_mm256_set1_ps(0x1.0e4020p-7f), b, _mm256_set1_ps(0x1.573e2ep-5f)), u,
            _mm256_fmadd_ps(_mm256_set1_ps(0x1.555e66p-3f), b, _mm256_set1_ps(0x1.fffdb6p-2f)));
        const V j = _mm256_fmadd_ps(p, u, _mm256_mul_ps(_mm256_set1_ps(0x1.ffffecp-1f), b));
        return _mm256_fmadd_ps(j, k, k);
    }

    // x / (1 + exp(-x))
    SUZU_AVX2 static inline V silu(V x) {
        const V neg = _mm256_xor_ps(x, _mm256_set1_ps(-0.0f));
        return _mm256_div_ps(x, _mm256_add_ps(_mm256_set1_ps(1.0f), vexp(neg)));
    }

    SUZU_AVX2 static inline float sum4(__m128 v) {   // (v0 + v1) + (v2 + v3)
        v = _mm_hadd_ps(v, v);
        return _mm_cvtss_f32(_mm_add_ss(v, _mm_movehdup_ps(v)));
    }

    SUZU_AVX2 static inline float dot(const float * a, const float * b, int n) {
        V s01 = _mm256_setzero_ps(), s23 = s01;   // 对应 ScalarOps 的四组四路累加
        int i = 0;
        for (; i + 16 <= n; i += 16) {
            s01 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s01);
            s23 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), s23);
        }
        const __m128 l = _mm_add_ps(_mm256_castps256_ps128(s01), _mm256_extractf128_ps(s01, 1));
        const __m128 h = _mm_add_ps(_mm256_castps256_ps128(s23), _mm256_extractf128_ps(s23, 1));
        float total = sum4(_mm_add_ps(l, h));
        for (; i < n; ++i) total = _mm_cvtss_f32(_mm_fmadd_ss(_mm_load_ss(a + i), _mm_load_ss(b + i), _mm_set_ss(total)));
        return total;
    }

    // 以下各函数的 n 都是 8 的倍数
    SUZU_AVX2 static inline void axpy(float * y, const float * x, float a, int n) {
        const V av = _mm256_set1_ps(a);
        for (int i = 0; i < n; i += 8)
            _mm256_storeu_ps(y + i, _mm256_fmadd_ps(_mm256_loadu_ps(x + i), av, _mm256_loadu_ps(y + i)));
    }

    SUZU_AVX2 static inline void rms_norm(const float * x, const float * w, int n, float eps, float * out) {
        const V inv = _mm256_set1_ps(1.0f / std::sqrt(dot(x, x, n) / static_cast<float>(n) + eps));
        for (int i = 0; i < n; i += 8) {
            V v = _mm256_mul_ps(_mm256_loadu_ps(x + i), inv);
            if (w) v = _mm256_mul_ps(v, _mm256_loadu_ps(w + i));
            _mm256_storeu_ps(out + i, v);
        }
    }

    SUZU_AVX2 static inline void conv_silu(const float * const * src, const float * const * w, int taps,
                                           const float * bias, int n, float * dst) {
        for (int d = 0; d < n; d += 8) {
            V u = _mm256_loadu_ps(bias + d);
            for (int a = 0; a < taps; ++a) u = _mm256_fmadd_ps(_mm256_loadu_ps(w[a] + d), _mm256_loadu_ps(src[a] + d), u);
            _mm256_storeu_ps(dst + d, silu(u));
        }
    }

    SUZU_AVX2 static inline void silu_mul(const float * gate, const float * up, int n, float * out) {
        for (int i = 0; i < n; i += 8)
            _mm256_storeu_ps(out + i, _mm256_mul_ps(silu(_mm256_loadu_ps(gate + i)), _mm256_loadu_ps(up + i)));
    }

    SUZU_AVX2 static inline void mul_silu_inplace(float * y, const float * g, int n) {
        for (int i = 0; i < n; i += 8)
            _mm256_storeu_ps(y + i, _mm256_mul_ps(_mm256_loadu_ps(y + i), silu(_mm256_loadu_ps(g + i))));
    }

    SUZU_AVX2 static inline void readout_pair(float * r, float * o, const float * S,
                                               const float * k, const float * q, float a, float b) {
        for (int c = 0; c < kHeadDim; c += 32) {
            V u[4], v[4];
            for (int j = 0; j < 4; ++j) {
                u[j] = _mm256_loadu_ps(r + c + 8 * j);
                v[j] = _mm256_loadu_ps(o + c + 8 * j);
            }
            for (int d = 0; d < kHeadDim; ++d) {
                const V x = _mm256_set1_ps(a * k[d]), y = _mm256_set1_ps(b * q[d]);
                for (int j = 0; j < 4; ++j) {
                    const V w = _mm256_loadu_ps(S + d * kHeadDim + c + 8 * j);
                    u[j] = _mm256_fmadd_ps(w, x, u[j]);
                    v[j] = _mm256_fmadd_ps(w, y, v[j]);
                }
            }
            for (int j = 0; j < 4; ++j) {
                _mm256_storeu_ps(r + c + 8 * j, u[j]);
                _mm256_storeu_ps(o + c + 8 * j, v[j]);
            }
        }
    }

    SUZU_AVX2 static inline void fold_rank1(float * S, const float * k, const float * r, float decay) {
        const V dv = _mm256_set1_ps(decay);
        for (int d = 0; d < kHeadDim; ++d) {
            float * row = S + static_cast<size_t>(d) * kHeadDim;
            const V kd = _mm256_set1_ps(k[d]);
            for (int e = 0; e < kHeadDim; e += 8)
                _mm256_storeu_ps(row + e, _mm256_fmadd_ps(_mm256_loadu_ps(r + e), kd, _mm256_mul_ps(_mm256_loadu_ps(row + e), dv)));
        }
    }

    SUZU_AVX2 static inline void expand_tile(const float * z, const float * g1_t, const float * g2, float beta, float * out16) {
        alignas(64) float h[256];
        const V nb = _mm256_set1_ps(-beta), one = _mm256_set1_ps(1.0f);
        for (int k = 0; k < 256; k += 8) {
            V u = _mm256_mul_ps(_mm256_loadu_ps(g1_t + k), _mm256_set1_ps(z[0]));
            for (int q = 1; q < 8; ++q) u = _mm256_fmadd_ps(_mm256_loadu_ps(g1_t + q * 256 + k), _mm256_set1_ps(z[q]), u);
            _mm256_store_ps(h + k, _mm256_div_ps(u, _mm256_add_ps(one, vexp(_mm256_mul_ps(nb, u)))));
        }
        // 每行四路累加，一个 256 位寄存器放两行
        for (int m = 0; m < 16; m += 8) {
            V s[4] = {_mm256_setzero_ps(), _mm256_setzero_ps(), _mm256_setzero_ps(), _mm256_setzero_ps()};
            const float * r = g2 + static_cast<size_t>(m) * 256;
            for (int k = 0; k < 256; k += 4) {
                const V hv = _mm256_broadcast_ps(reinterpret_cast<const __m128 *>(h + k));
                for (int j = 0; j < 4; ++j) {
                    const V two = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(r + 2 * j * 256 + k)),
                                                       _mm_loadu_ps(r + (2 * j + 1) * 256 + k), 1);
                    s[j] = _mm256_fmadd_ps(two, hv, s[j]);
                }
            }
            for (int j = 0; j < 4; ++j) {
                out16[m + 2 * j] = sum4(_mm256_castps256_ps128(s[j]));
                out16[m + 2 * j + 1] = sum4(_mm256_extractf128_ps(s[j], 1));
            }
        }
    }
};

// 除通用内核外，x86 的各内核都要求 AVX2 与 FMA
inline bool use_avx2_aux(const nn::Kernels & k) { return std::strcmp(k.name, "scalar") != 0; }

}  // namespace suzu::refiner_ops
#else
#define SUZU_REFINER_HAS_AVX2 0
#endif
