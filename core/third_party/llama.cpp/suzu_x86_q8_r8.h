// Included by suzu_q8_r8.h on x86-64, inside the build-tree copy of ggml-cpu/repack.cpp. b11632 has no
// x86 Q8_0 repack (ime-191). Two kernels, both reading b11632's Q8_0 activations, so outputs differ from
// the plain path only in float summation order:
// - AVX-512 VNNI: eight-row interleave adapted from llama.cpp-ng 3544bd0f3 (MIT; memdb-docs
//   ime/research/inference/r8-repack/patches/01-…patch). Only this code is compiled for AVX-512 and it is
//   selected at load time when the CPU and OS support it, so the DLL keeps the AVX2 baseline.
// - AVX2: Q8_0_R8 layout and maddubs dot product of ik_llama.cpp (MIT, cbccaf35,
//   iqk_gemm_legacy_quants.cpp mul_mat_q8_0_r8_q8_2_avx2), with b11632's fp16 activation scales instead of
//   ik's bf16 Q8_2. Same layout as the ARM kernel in suzu_q8_r8.h.
// SUZU_X86_R8=0 turns the repack off, SUZU_X86_R8=avx2 forces the AVX2 kernel.
#pragma once

#include <immintrin.h>
#include <cstdlib>
#include <cstring>
#include <memory>
#if defined(_WIN32)
#include "suzu_r8_cache.h"
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace ggml::cpu::repack {

#define SUZU_AVX512_VNNI __attribute__((target("avx512f,avx512bw,avx512vl,avx512vnni,avx2,fma,f16c")))

// AVX-512 VNNI. Four groups of eight bytes: group k holds input channels 8k..8k+7 of the eight outputs.
struct suzu_x86_vnni {
    struct block {
        ggml_half d[8];
        int8_t qs[4][8][8];
    };
    static constexpr int64_t cache_tag = 1 << 20;   // keeps the two layouts apart in the R8 file cache
    static constexpr const char * name = "suzu_q8x86_vnni";

    static void pack_block(block & dst, const block_q8_0 * const * rows, int64_t b) {
        for (int i = 0; i < 8; ++i) {
            const auto & w = rows[i][b];
            dst.d[i] = w.d;
            for (int k = 0; k < 4; ++k) memcpy(dst.qs[k][i], w.qs + 8 * k, 8);
        }
    }

    // Up to four activation rows share each weight load. The weight sign moves onto the activation so
    // that vpdpbusd (unsigned x signed) sees |w|; Q8_0 weights stay within [-127, 127].
    template<int Rows>
    SUZU_AVX512_VNNI static void tile(const block * w, const block_q8_0 * x, float * out, int64_t blocks,
                                      int64_t stride) {
        const __m512i zero = _mm512_setzero_si512();
        __m256 acc[Rows];
        for (int r = 0; r < Rows; ++r) acc[r] = _mm256_setzero_ps();
        for (int64_t b = 0; b < blocks; ++b) {
            __m512i dot[Rows];
            for (int r = 0; r < Rows; ++r) dot[r] = _mm512_setzero_si512();
            for (int k = 0; k < 4; ++k) {
                const __m512i wv = _mm512_loadu_si512(w[b].qs[k]);
                const __m512i aw = _mm512_abs_epi8(wv);
                const __mmask64 neg = _mm512_movepi8_mask(wv);
                for (int r = 0; r < Rows; ++r) {
                    int64_t a8;
                    memcpy(&a8, x[r * blocks + b].qs + 8 * k, sizeof(a8));
                    const __m512i av = _mm512_set1_epi64(a8);
                    dot[r] = _mm512_dpbusd_epi32(dot[r], aw, _mm512_mask_sub_epi8(av, neg, zero, av));
                }
            }
            const __m256 dw = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w[b].d)));
            for (int r = 0; r < Rows; ++r) {
                // Each output owns two adjacent int32 lanes; fold them into one.
                const __m512i pair = _mm512_add_epi32(dot[r], _mm512_srli_epi64(dot[r], 32));
                const __m256i sum = _mm512_cvtepi64_epi32(pair);
                const __m256 scale = _mm256_mul_ps(dw, _mm256_set1_ps(GGML_CPU_FP16_TO_FP32(x[r * blocks + b].d)));
                acc[r] = _mm256_fmadd_ps(_mm256_cvtepi32_ps(sum), scale, acc[r]);
            }
        }
        for (int r = 0; r < Rows; ++r) _mm256_storeu_ps(out + r * stride, acc[r]);
    }
};

// AVX2. Each 32-byte vector holds the same four input channels for the eight outputs.
struct suzu_x86_avx2 {
    struct block {
        ggml_half d[8];
        int8_t qs[8][32];
    };
    static constexpr int64_t cache_tag = 0;
    static constexpr const char * name = "suzu_q8x86_avx2";

    static void pack_block(block & dst, const block_q8_0 * const * rows, int64_t b) {
        for (int i = 0; i < 8; ++i) {
            const auto & w = rows[i][b];
            dst.d[i] = w.d;
            for (int k = 0; k < 8; ++k) memcpy(dst.qs[k] + 4 * i, w.qs + 4 * k, 4);
        }
    }

    // maddubs(|w|, sign(a, w)) stays within int16: 2 * 127 * 127 < 32767.
    template<int Rows>
    static void tile(const block * w, const block_q8_0 * x, float * out, int64_t blocks, int64_t stride) {
        const __m256i ones = _mm256_set1_epi16(1);
        __m256 acc[Rows];
        for (int r = 0; r < Rows; ++r) acc[r] = _mm256_setzero_ps();
        for (int64_t b = 0; b < blocks; ++b) {
            __m256i sum[Rows];
            for (int r = 0; r < Rows; ++r) sum[r] = _mm256_setzero_si256();
            for (int half = 0; half < 2; ++half) {
                __m256i qx[4], sx[4];
                for (int j = 0; j < 4; ++j) {
                    qx[j] = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(w[b].qs[4 * half + j]));
                    sx[j] = _mm256_sign_epi8(qx[j], qx[j]);
                }
                for (int r = 0; r < Rows; ++r) {
                    const __m128i y128 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(x[r * blocks + b].qs + 16 * half));
                    const __m256i y = _mm256_broadcastsi128_si256(y128);
                    const __m256i p0 = _mm256_maddubs_epi16(sx[0], _mm256_sign_epi8(_mm256_shuffle_epi32(y, 0x00), qx[0]));
                    const __m256i p1 = _mm256_maddubs_epi16(sx[1], _mm256_sign_epi8(_mm256_shuffle_epi32(y, 0x55), qx[1]));
                    const __m256i p2 = _mm256_maddubs_epi16(sx[2], _mm256_sign_epi8(_mm256_shuffle_epi32(y, 0xaa), qx[2]));
                    const __m256i p3 = _mm256_maddubs_epi16(sx[3], _mm256_sign_epi8(_mm256_shuffle_epi32(y, 0xff), qx[3]));
                    sum[r] = _mm256_add_epi32(sum[r], _mm256_add_epi32(
                        _mm256_add_epi32(_mm256_madd_epi16(ones, p0), _mm256_madd_epi16(ones, p1)),
                        _mm256_add_epi32(_mm256_madd_epi16(ones, p2), _mm256_madd_epi16(ones, p3))));
                }
            }
            const __m256 dw = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w[b].d)));
            for (int r = 0; r < Rows; ++r) {
                const __m256 scale = _mm256_mul_ps(dw, _mm256_set1_ps(GGML_CPU_FP16_TO_FP32(x[r * blocks + b].d)));
                acc[r] = _mm256_fmadd_ps(_mm256_cvtepi32_ps(sum[r]), scale, acc[r]);
            }
        }
        for (int r = 0; r < Rows; ++r) _mm256_storeu_ps(out + r * stride, acc[r]);
    }
};

template<class K>
class suzu_q8x86 final : public tensor_traits_base {
    using block = typename K::block;
    static_assert(QK8_0 == 32 && sizeof(block) == 8 * sizeof(block_q8_0));
#if defined(_WIN32)
    // 重排结果优先放在只读文件映射里（%LOCALAPPDATA%\Suzu\cache\r8-v2），ggml 分配的缓冲区保持不碰，
    // 不进工作集；多个进程、两个模型共用同一份物理页
    std::shared_ptr<void> mapping;
#endif

    int repack(ggml_tensor * t, const void * data, size_t size) override {
        GGML_ASSERT(size == ggml_nbytes(t) && t->ne[1] % 8 == 0);
        GGML_LOG_DEBUG("repack tensor %s with %s\n", t->name, K::name);
#if defined(_WIN32)
        if (auto * cache = suzu::R8Cache::current) {
            auto mapped = cache->get(data, size, t->ne[0] + K::cache_tag, [&](void * dst) { pack(t, data, dst); });
            if (mapped) {
                auto traits = std::make_shared<suzu_q8x86<K>>();
                traits->mapping = std::move(mapped);
                cache->owners->push_back(traits);
                t->extra = traits.get();
                return 0;
            }
        }
        if (mapping) mapping.reset();
#endif
        pack(t, data, t->data);
        return 0;
    }

    static void pack(const ggml_tensor * t, const void * data, void * output) {
        const auto * src = static_cast<const block_q8_0 *>(data);
        auto * dst = static_cast<block *>(output);
        const int64_t blocks = t->ne[0] / QK8_0;
        for (int64_t col = 0; col < t->ne[1]; col += 8) {
            const block_q8_0 * rows[8];
            for (int i = 0; i < 8; ++i) rows[i] = src + (col + i) * blocks;
            for (int64_t b = 0; b < blocks; ++b, ++dst) K::pack_block(*dst, rows, b);
        }
    }

    bool work_size(int, const ggml_tensor * op, size_t & size) override {
        if (op->op != GGML_OP_MUL_MAT) return false;
        size = ggml_row_size(GGML_TYPE_Q8_0, ggml_nelements(op->src[1]));
        return true;
    }

    bool compute_forward(ggml_compute_params * p, ggml_tensor * op) override {
        if (op->op != GGML_OP_MUL_MAT) return false;
        const ggml_tensor * w = op->src[0];
        const ggml_tensor * x = op->src[1];
        const int64_t blocks = w->ne[0] / QK8_0;
        const int64_t rows = ggml_nrows(x);
        GGML_ASSERT(x->type == GGML_TYPE_F32 && x->nb[0] == sizeof(float));
        GGML_ASSERT(ggml_is_contiguous(op) && p->wsize >= ggml_row_size(GGML_TYPE_Q8_0, ggml_nelements(x)));
        auto * a = static_cast<block_q8_0 *>(p->wdata);
        auto quantize = ggml_get_type_traits_cpu(GGML_TYPE_Q8_0)->from_float;
        for (int64_t r = p->ith; r < rows; r += p->nth) {
            const int64_t plane = r / x->ne[1];
            const auto * row = static_cast<const char *>(x->data) + (r % x->ne[1]) * x->nb[1]
                             + (plane % x->ne[2]) * x->nb[2] + (plane / x->ne[2]) * x->nb[3];
            quantize(reinterpret_cast<const float *>(row), a + r * blocks, x->ne[0]);
        }
        ggml_barrier(p->threadpool);

        const int64_t groups = w->ne[1] / 8;
        const void * data = w->data;
#if defined(_WIN32)
        if (mapping) data = mapping.get();
#endif
        const int64_t end = groups * (p->ith + 1) / p->nth;
        for (int64_t g = groups * p->ith / p->nth; g < end; ++g) {
            const auto * weights = static_cast<const block *>(data) + g * blocks;
            for (int64_t r = 0; r < rows; r += 4) {
                float * dst = static_cast<float *>(op->data) + r * w->ne[1] + g * 8;
                const auto * src = a + r * blocks;
                switch (rows - r) {
                    case 1: K::template tile<1>(weights, src, dst, blocks, w->ne[1]); break;
                    case 2: K::template tile<2>(weights, src, dst, blocks, w->ne[1]); break;
                    case 3: K::template tile<3>(weights, src, dst, blocks, w->ne[1]); break;
                    default: K::template tile<4>(weights, src, dst, blocks, w->ne[1]); break;
                }
            }
        }
        return true;
    }
};

// AVX-512 F/BW/VL/VNNI in the CPU, and ZMM state enabled by the OS.
__attribute__((target("xsave"))) static bool suzu_cpu_has_avx512_vnni() {
    unsigned int r[4] = {};
#if defined(_MSC_VER)
    auto cpuid = [&](int leaf, int sub) { __cpuidex(reinterpret_cast<int *>(r), leaf, sub); };
#else
    auto cpuid = [&](int leaf, int sub) { __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]); };
#endif
    cpuid(0, 0);
    if (r[0] < 7) return false;
    cpuid(1, 0);
    if (!(r[2] & (1u << 27))) return false;                       // OSXSAVE
    if ((_xgetbv(0) & 0xE6) != 0xE6) return false;                 // XMM, YMM, opmask, ZMM state
    cpuid(7, 0);
    const bool f = r[1] & (1u << 16), bw = r[1] & (1u << 30), vl = r[1] & (1u << 31);
    const bool vnni = r[2] & (1u << 11);
    return f && bw && vl && vnni;
}

} // namespace ggml::cpu::repack

static const ggml::cpu::tensor_traits * suzu_select_q8_r8(const ggml_tensor * w) {
    using namespace ggml::cpu::repack;
    if (w->type != GGML_TYPE_Q8_0 || ggml_n_dims(w) != 2 || w->ne[1] % 8 != 0) return nullptr;
    static const int choice = [] {
        const char * env = std::getenv("SUZU_X86_R8");
        if (env && env[0] == '0') return 0;
        if (env && std::strcmp(env, "avx2") == 0) return 1;
        return suzu_cpu_has_avx512_vnni() ? 2 : 1;   // the DLL baseline is AVX2
    }();
    static const suzu_q8x86<suzu_x86_avx2> avx2;
    static const suzu_q8x86<suzu_x86_vnni> vnni;
    switch (choice) {
        case 2: return &vnni;
        case 1: return &avx2;
        default: return nullptr;
    }
}
