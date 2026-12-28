// x86-64 的内核。指令集用函数级 target 打开，编译选项不必带 -mavx2：DLL 的基线不变，运行时按 CPU 选用。
//  - AVX2：八列布局，maddubs 点积，来自 ik_llama.cpp（MIT，cbccaf35，iqk_gemm_legacy_quants.cpp）。
//  - AVX-VNNI：同一布局，点积换成 256 位 vpdpbusd（12 代酷睿起、Zen 5，没有 AVX-512 的机器也有）。
//  - AVX-512 VNNI：十六列布局。激活加 128 变成无符号数，直接作 vpdpbusd 的无符号操作数，
//    多出来的 128·Σw 事先算好存在权重里，省掉逐行取绝对值与变号。
#if defined(__x86_64__) || defined(_M_X64)

#include <cmath>
#include <cstring>
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

#include "infer/native/kernels.h"

#if defined(__clang__)
#define SUZU_TARGET_PUSH(x) _Pragma(SUZU_STR(clang attribute push(__attribute__((target(x))), apply_to = function)))
#define SUZU_TARGET_POP _Pragma("clang attribute pop")
#define SUZU_STR(x) #x
#elif defined(__GNUC__)
#define SUZU_STR(x) #x
#define SUZU_TARGET_PUSH(x) _Pragma("GCC push_options") _Pragma(SUZU_STR(GCC target(x)))
#define SUZU_TARGET_POP _Pragma("GCC pop_options")
#else   // cl.exe 不需要声明指令集
#define SUZU_TARGET_PUSH(x)
#define SUZU_TARGET_POP
#endif

namespace suzu::nn {

SUZU_TARGET_PUSH("avx2,fma,f16c")
namespace avx2 {

using V = __m256;
inline V set1(float x) { return _mm256_set1_ps(x); }
inline V load(const float * p) { return _mm256_loadu_ps(p); }
inline void store(float * p, V v) { _mm256_storeu_ps(p, v); }
inline V load_half(const half * p) { return _mm256_cvtph_ps(_mm_loadu_si128((const __m128i *)p)); }
inline void store_half(half * p, V v) { _mm_storeu_si128((__m128i *)p, _mm256_cvtps_ph(v, _MM_FROUND_TO_NEAREST_INT)); }
inline V load_i8(const int8_t * p) { return _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64((const __m128i *)p))); }
inline V add(V a, V b) { return _mm256_add_ps(a, b); }
inline V sub(V a, V b) { return _mm256_sub_ps(a, b); }
inline V mul(V a, V b) { return _mm256_mul_ps(a, b); }
inline V div(V a, V b) { return _mm256_div_ps(a, b); }
inline V vmax(V a, V b) { return _mm256_max_ps(a, b); }
inline V vmin(V a, V b) { return _mm256_min_ps(a, b); }
inline V fmadd(V a, V b, V c) { return _mm256_fmadd_ps(a, b, c); }
inline V fnmadd(V a, V b, V c) { return _mm256_fnmadd_ps(a, b, c); }
inline V pow2_bits(V z) {
    return _mm256_castsi256_ps(_mm256_add_epi32(_mm256_slli_epi32(_mm256_castps_si256(z), 23), _mm256_set1_epi32(0x3f800000)));
}
inline float hsum(V v) {
    __m128 s = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    return _mm_cvtss_f32(_mm_add_ss(s, _mm_movehdup_ps(s)));
}
inline float half_to_float(half h) { return _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128(h))); }
inline float round_to_half(float f) {
    return _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtps_ph(_mm_set_ss(f), _MM_FROUND_TO_NEAREST_INT)));
}

#include "infer/native/float_ops.inl"

template<bool Unsigned>
static void quantize(const float * x, int blocks, uint8_t * q, float * d) {
    const V abs = _mm256_castsi256_ps(_mm256_set1_epi32(0x7fffffff));
    const __m256i order = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7);
    for (int b = 0; b < blocks; b++, x += kBlock, q += kBlock) {
        V v[4], m = _mm256_setzero_ps();
        for (int i = 0; i < 4; i++) { v[i] = load(x + 8 * i); m = vmax(m, _mm256_and_ps(abs, v[i])); }
        __m128 t = _mm_max_ps(_mm256_castps256_ps128(m), _mm256_extractf128_ps(m, 1));
        t = _mm_max_ps(t, _mm_movehl_ps(t, t));
        const float peak = _mm_cvtss_f32(_mm_max_ss(t, _mm_movehdup_ps(t)));
        d[b] = round_to_half(peak / 127.0f);
        const V id = set1(peak != 0 ? 127.0f / peak : 0.0f);
        __m256i n[4];
        for (int i = 0; i < 4; i++) n[i] = _mm256_cvtps_epi32(mul(v[i], id));
        __m256i r = _mm256_packs_epi16(_mm256_packs_epi32(n[0], n[1]), _mm256_packs_epi32(n[2], n[3]));
        r = _mm256_permutevar8x32_epi32(r, order);
        if (Unsigned) r = _mm256_xor_si256(r, _mm256_set1_epi8((char)0x80));
        _mm256_storeu_si256((__m256i *)q, r);
    }
}

// 每个 32 字节向量是八个输出的同一组四个输入
struct Block8 { half d[8]; int8_t q[8][32]; };

static void pack(const Q8Block * const * rows, int blocks, void * group) {
    auto * dst = static_cast<Block8 *>(group);
    for (int b = 0; b < blocks; b++)
        for (int i = 0; i < 8; i++) {
            dst[b].d[i] = rows[i][b].d;
            for (int k = 0; k < 8; k++) std::memcpy(dst[b].q[k] + 4 * i, rows[i][b].q + 4 * k, 4);
        }
}

// maddubs(|w|, sign(a, w)) 不会溢出 int16：2 × 127 × 127 < 32767
template<int R>
static void tile(const Block8 * w, int blocks, const uint8_t * q, const float * d, const float * bias, float * out, int stride) {
    const __m256i ones = _mm256_set1_epi16(1);
    __m256 acc[R];
    for (int r = 0; r < R; r++) acc[r] = _mm256_setzero_ps();
    for (int b = 0; b < blocks; b++) {
        __m256i sum[R];
        for (int r = 0; r < R; r++) sum[r] = _mm256_setzero_si256();
        for (int k = 0; k < 8; k++) {
            const __m256i wv = _mm256_loadu_si256((const __m256i *)w[b].q[k]);
            const __m256i aw = _mm256_sign_epi8(wv, wv);
            for (int r = 0; r < R; r++) {
                int32_t a4;
                std::memcpy(&a4, q + ((size_t)r * blocks + b) * kBlock + 4 * k, 4);
                const __m256i p = _mm256_maddubs_epi16(aw, _mm256_sign_epi8(_mm256_set1_epi32(a4), wv));
                sum[r] = _mm256_add_epi32(sum[r], _mm256_madd_epi16(ones, p));
            }
        }
        const __m256 dw = load_half(w[b].d);
        for (int r = 0; r < R; r++)
            acc[r] = _mm256_fmadd_ps(_mm256_cvtepi32_ps(sum[r]), _mm256_mul_ps(dw, _mm256_set1_ps(d[r * blocks + b])), acc[r]);
    }
    const __m256 bv = bias ? _mm256_loadu_ps(bias) : _mm256_setzero_ps();
    for (int r = 0; r < R; r++) _mm256_storeu_ps(out + r * stride, bias ? _mm256_add_ps(acc[r], bv) : acc[r]);
}

static void matmul(const void * group, int blocks, const uint8_t * q, const float * d, int rows, const float * bias,
                   float * out, int stride) {
    const auto * w = static_cast<const Block8 *>(group);
    while (rows > 0) {   // 16 个向量寄存器，一次最多四行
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

}  // namespace avx2
SUZU_TARGET_POP

SUZU_TARGET_PUSH("avx2,fma,f16c,avxvnni")
namespace avxvnni {

using avx2::Block8;

template<int R>
static void tile_vnni(const Block8 * w, int blocks, const uint8_t * q, const float * d, const float * bias, float * out, int stride) {
    __m256 acc[R];
    for (int r = 0; r < R; r++) acc[r] = _mm256_setzero_ps();
    for (int b = 0; b < blocks; b++) {
        __m256i sum[R];
        for (int r = 0; r < R; r++) sum[r] = _mm256_setzero_si256();
        for (int k = 0; k < 8; k++) {
            const __m256i wv = _mm256_loadu_si256((const __m256i *)w[b].q[k]);
            const __m256i aw = _mm256_sign_epi8(wv, wv);
            for (int r = 0; r < R; r++) {
                int32_t a4;
                std::memcpy(&a4, q + ((size_t)r * blocks + b) * kBlock + 4 * k, 4);
                sum[r] = _mm256_dpbusd_avx_epi32(sum[r], aw, _mm256_sign_epi8(_mm256_set1_epi32(a4), wv));
            }
        }
        const __m256 dw = _mm256_cvtph_ps(_mm_loadu_si128((const __m128i *)w[b].d));
        for (int r = 0; r < R; r++)
            acc[r] = _mm256_fmadd_ps(_mm256_cvtepi32_ps(sum[r]), _mm256_mul_ps(dw, _mm256_set1_ps(d[r * blocks + b])), acc[r]);
    }
    const __m256 bv = bias ? _mm256_loadu_ps(bias) : _mm256_setzero_ps();
    for (int r = 0; r < R; r++) _mm256_storeu_ps(out + r * stride, bias ? _mm256_add_ps(acc[r], bv) : acc[r]);
}

static void matmul(const void * group, int blocks, const uint8_t * q, const float * d, int rows, const float * bias,
                   float * out, int stride) {
    const auto * w = static_cast<const Block8 *>(group);
    while (rows > 0) {
        const int n = rows < 4 ? rows : 4;
        switch (n) {
            case 1: tile_vnni<1>(w, blocks, q, d, bias, out, stride); break;
            case 2: tile_vnni<2>(w, blocks, q, d, bias, out, stride); break;
            case 3: tile_vnni<3>(w, blocks, q, d, bias, out, stride); break;
            default: tile_vnni<4>(w, blocks, q, d, bias, out, stride); break;
        }
        rows -= n; q += (size_t)n * blocks * kBlock; d += n * blocks; out += n * stride;
    }
}

}  // namespace avxvnni
SUZU_TARGET_POP

SUZU_TARGET_PUSH("avx512f,avx512bw,avx512vl,avx512vnni,avx2,fma,f16c")
namespace avx512 {

// 576 = 9 × 64 字节，整组按缓存行对齐
struct Block16 {
    int8_t q[8][64];     // 每个向量是十六个输出的同一组四个输入
    half d[16];
    int16_t sum[16];     // 每个输出这一块的 Σw
};
static_assert(sizeof(Block16) == 576);

static void pack(const Q8Block * const * rows, int blocks, void * group) {
    auto * dst = static_cast<Block16 *>(group);
    for (int b = 0; b < blocks; b++)
        for (int i = 0; i < 16; i++) {
            const Q8Block & s = rows[i][b];
            int sum = 0;
            for (int j = 0; j < kBlock; j++) sum += s.q[j];
            dst[b].d[i] = s.d;
            dst[b].sum[i] = (int16_t)sum;
            for (int k = 0; k < 8; k++) std::memcpy(dst[b].q[k] + 4 * i, s.q + 4 * k, 4);
        }
}

template<int R>
static void tile(const Block16 * w, int blocks, const uint8_t * q, const float * d, const float * bias, float * out, int stride) {
    __m512 acc[R];
    for (int r = 0; r < R; r++) acc[r] = _mm512_setzero_ps();
    for (int b = 0; b < blocks; b++) {
        const __m512i comp = _mm512_slli_epi32(_mm512_cvtepi16_epi32(_mm256_load_si256((const __m256i *)w[b].sum)), 7);
        const __m512i start = _mm512_sub_epi32(_mm512_setzero_si512(), comp);
        __m512i dot[R];
        for (int r = 0; r < R; r++) dot[r] = start;
        for (int k = 0; k < 8; k++) {
            const __m512i wv = _mm512_load_si512(w[b].q[k]);
            for (int r = 0; r < R; r++) {
                int32_t a4;
                std::memcpy(&a4, q + ((size_t)r * blocks + b) * kBlock + 4 * k, 4);
                dot[r] = _mm512_dpbusd_epi32(dot[r], _mm512_set1_epi32(a4), wv);
            }
        }
        const __m512 dw = _mm512_cvtph_ps(_mm256_load_si256((const __m256i *)w[b].d));
        for (int r = 0; r < R; r++)
            acc[r] = _mm512_fmadd_ps(_mm512_cvtepi32_ps(dot[r]), _mm512_mul_ps(dw, _mm512_set1_ps(d[r * blocks + b])), acc[r]);
    }
    const __m512 bv = bias ? _mm512_loadu_ps(bias) : _mm512_setzero_ps();
    for (int r = 0; r < R; r++) _mm512_storeu_ps(out + r * stride, bias ? _mm512_add_ps(acc[r], bv) : acc[r]);
}

static void matmul(const void * group, int blocks, const uint8_t * q, const float * d, int rows, const float * bias,
                   float * out, int stride) {
    const auto * w = static_cast<const Block16 *>(group);
    switch (rows) {
        case 1: tile<1>(w, blocks, q, d, bias, out, stride); break;
        case 2: tile<2>(w, blocks, q, d, bias, out, stride); break;
        case 3: tile<3>(w, blocks, q, d, bias, out, stride); break;
        case 4: tile<4>(w, blocks, q, d, bias, out, stride); break;
        case 5: tile<5>(w, blocks, q, d, bias, out, stride); break;
        case 6: tile<6>(w, blocks, q, d, bias, out, stride); break;
        case 7: tile<7>(w, blocks, q, d, bias, out, stride); break;
        default: tile<8>(w, blocks, q, d, bias, out, stride); break;
    }
}

}  // namespace avx512
SUZU_TARGET_POP

#define SUZU_AVX2_FLOAT_OPS avx2::norm, avx2::add_to, avx2::embed, avx2::gelu, avx2::to_half, avx2::attend, avx2::diff, avx2::normalizer
const Kernels kAvx2Kernels = {"avx2", 8, 0, sizeof(avx2::Block8), avx2::pack, avx2::matmul, avx2::quantize<false>, SUZU_AVX2_FLOAT_OPS};
const Kernels kAvxVnniKernels = {"avxvnni", 8, 0, sizeof(avx2::Block8), avx2::pack, avxvnni::matmul, avx2::quantize<false>, SUZU_AVX2_FLOAT_OPS};
const Kernels kAvx512Kernels = {"avx512vnni", 16, 1 << 21, sizeof(avx512::Block16), avx512::pack, avx512::matmul, avx2::quantize<true>, SUZU_AVX2_FLOAT_OPS};

namespace {

struct Cpu { bool avx2 = false, avxvnni = false, avx512vnni = false; };

SUZU_TARGET_PUSH("xsave")
unsigned long long read_xcr0() { return _xgetbv(0); }
SUZU_TARGET_POP

Cpu detect() {
    unsigned r[4] = {};
#if defined(_MSC_VER)
    auto id = [&](int leaf, int sub) { __cpuidex(reinterpret_cast<int *>(r), leaf, sub); };
#else
    auto id = [&](int leaf, int sub) { __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]); };
#endif
    Cpu c;
    id(0, 0);
    if (r[0] < 7) return c;
    id(1, 0);
    const bool fma = r[2] >> 12 & 1, osxsave = r[2] >> 27 & 1, f16c = r[2] >> 29 & 1;
    if (!osxsave) return c;
    const auto xcr = read_xcr0();
    if ((xcr & 6) != 6) return c;                         // 操作系统保存 YMM
    id(7, 0);
    c.avx2 = fma && f16c && (r[1] >> 5 & 1);
    const unsigned max_sub = r[0];
    c.avx512vnni = c.avx2 && (xcr & 0xE6) == 0xE6 && (r[1] >> 16 & 1) && (r[1] >> 30 & 1) && (r[1] >> 31 & 1) && (r[2] >> 11 & 1);
    if (max_sub >= 1) { id(7, 1); c.avxvnni = c.avx2 && (r[0] >> 4 & 1); }
    return c;
}

}  // namespace

const Kernels * find_kernels(const char * name) {
    static const Cpu cpu = detect();
    if (cpu.avx512vnni && !std::strcmp(name, "avx512vnni")) return &kAvx512Kernels;
    if (cpu.avxvnni && !std::strcmp(name, "avxvnni")) return &kAvxVnniKernels;
    if (cpu.avx2 && !std::strcmp(name, "avx2")) return &kAvx2Kernels;
    return std::strcmp(name, "scalar") ? nullptr : &kScalarKernels;
}

}  // namespace suzu::nn
#endif
