// Included by the build-tree copy of ggml-cpu/repack.cpp, after tensor_traits_base.
// Eight-output tiling inspired by ik_llama.cpp (cbccaf35, iqk_gemm_legacy_quants.cpp).
// The layout is private to CPU_REPACK. GGUF weights and b11632 activation quantization stay unchanged.
#pragma once

#if defined(__aarch64__) && defined(__ARM_FEATURE_DOTPROD)
#include <arm_neon.h>
#if defined(__APPLE__) || defined(__ANDROID__)
#include "suzu_r8_cache.h"
#endif

namespace ggml::cpu::repack {

// Each pair of vectors holds the same four input channels for eight outputs.
struct suzu_q8_block {
    ggml_half d[8];
    int8_t qs[8][32];
};
static_assert(QK8_0 == 32 && sizeof(suzu_q8_block) == 8 * sizeof(block_q8_0));

class suzu_q8_r8 final : public tensor_traits_base {
#if defined(__APPLE__) || defined(__ANDROID__)
    std::shared_ptr<void> mapping;
#endif
    int repack(ggml_tensor * t, const void * data, size_t size) override {
        GGML_ASSERT(size == ggml_nbytes(t) && t->ne[1] % 8 == 0);
        GGML_LOG_DEBUG("repack tensor %s with suzu_q8_r8\n", t->name);
#if defined(__APPLE__) || defined(__ANDROID__)
        if (auto * cache = suzu::R8Cache::current) {
            auto mapped = cache->get(data, size, t->ne[0], [&](void * dst) { pack(t, data, dst); });
            if (mapped) {
                // Keep ggml's allocation and offsets intact, leaving its pages untouched.
                auto traits = std::make_shared<suzu_q8_r8>();
                traits->mapping = std::move(mapped);
                cache->owners->push_back(traits);
                t->extra = traits.get();
                suzu::R8Cache::release_source(data, size);
                return 0;
            }
        }
        if (mapping) mapping.reset();
#endif
        pack(t, data, t->data);
#if defined(__APPLE__) || defined(__ANDROID__)
        suzu::R8Cache::release_source(data, size);
#endif
        return 0;
    }

    static void pack(const ggml_tensor * t, const void * data, void * output) {
        const auto * src = static_cast<const block_q8_0 *>(data);
        auto * dst = static_cast<suzu_q8_block *>(output);
        const int64_t blocks = t->ne[0] / QK8_0;
        for (int64_t col = 0; col < t->ne[1]; col += 8) {
            for (int64_t b = 0; b < blocks; ++b, ++dst) {
                for (int i = 0; i < 8; ++i) {
                    const auto & w = src[(col + i) * blocks + b];
                    dst->d[i] = w.d;
                    for (int k = 0; k < 8; ++k) {
                        memcpy(dst->qs[k] + 4 * i, w.qs + 4 * k, 4);
                    }
                }
            }
        }
    }

    bool work_size(int, const ggml_tensor * op, size_t & size) override {
        if (op->op != GGML_OP_MUL_MAT) return false;
        size = ggml_row_size(GGML_TYPE_Q8_0, ggml_nelements(op->src[1]));
        return true;
    }

    // Specialize the remainder as well. Two or three tokens share one weight load.
    template<int Rows>
    static void tile(const suzu_q8_block * w, const block_q8_0 * x, float * out,
                     int64_t blocks, int64_t stride) {
        float32x4_t sum[Rows][2] = {};
        for (int64_t b = 0; b < blocks; ++b) {
            const float16x8_t scales = vreinterpretq_f16_u16(vld1q_u16(w[b].d));
            const float32x4_t lo = vcvt_f32_f16(vget_low_f16(scales));
            const float32x4_t hi = vcvt_f32_f16(vget_high_f16(scales));
            int32x4_t dot[Rows][2] = {};
            for (int half = 0; half < 2; ++half) {
                int8x16_t a[Rows];
                for (int r = 0; r < Rows; ++r) {
                    a[r] = vld1q_s8(x[r * blocks + b].qs + half * 16);
                }
                for (int lane = 0; lane < 4; ++lane) {
                    const int8_t * q = w[b].qs[4 * half + lane];
                    const int8x16_t wl = vld1q_s8(q);
                    const int8x16_t wh = vld1q_s8(q + 16);
                    for (int r = 0; r < Rows; ++r) {
                        const int8x16_t v = vreinterpretq_s8_s32(vdupq_n_s32(vreinterpretq_s32_s8(a[r])[lane]));
                        dot[r][0] = vdotq_s32(dot[r][0], wl, v);
                        dot[r][1] = vdotq_s32(dot[r][1], wh, v);
                    }
                }
            }
            for (int r = 0; r < Rows; ++r) {
                const float d = GGML_CPU_FP16_TO_FP32(x[r * blocks + b].d);
                sum[r][0] = vfmaq_f32(sum[r][0], vmulq_n_f32(lo, d), vcvtq_f32_s32(dot[r][0]));
                sum[r][1] = vfmaq_f32(sum[r][1], vmulq_n_f32(hi, d), vcvtq_f32_s32(dot[r][1]));
            }
        }
        for (int r = 0; r < Rows; ++r) {
            vst1q_f32(out + r * stride, sum[r][0]);
            vst1q_f32(out + r * stride + 4, sum[r][1]);
        }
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
#if defined(__APPLE__) || defined(__ANDROID__)
        if (mapping) data = mapping.get();
#endif
        const int64_t end = groups * (p->ith + 1) / p->nth;
        for (int64_t g = groups * p->ith / p->nth; g < end; ++g) {
            const auto * weights = static_cast<const suzu_q8_block *>(data) + g * blocks;
            for (int64_t r = 0; r < rows; r += 4) {
                float * dst = static_cast<float *>(op->data) + r * w->ne[1] + g * 8;
                const auto * src = a + r * blocks;
                switch (rows - r) {
                    case 1: tile<1>(weights, src, dst, blocks, w->ne[1]); break;
                    case 2: tile<2>(weights, src, dst, blocks, w->ne[1]); break;
                    case 3: tile<3>(weights, src, dst, blocks, w->ne[1]); break;
                    default: tile<4>(weights, src, dst, blocks, w->ne[1]); break;
                }
            }
        }
        return true;
    }
};

} // namespace ggml::cpu::repack

static const ggml::cpu::tensor_traits * suzu_select_q8_r8(const ggml_tensor * w) {
    if (w->type != GGML_TYPE_Q8_0 || ggml_n_dims(w) != 2 || w->ne[1] % 8 != 0) return nullptr;
    static const ggml::cpu::repack::suzu_q8_r8 kernel;
    return &kernel;
}
#elif defined(__x86_64__) || defined(_M_X64)
#include "suzu_x86_q8_r8.h"
#else
static const ggml::cpu::tensor_traits * suzu_select_q8_r8(const ggml_tensor *) {
    return nullptr;
}
#endif
