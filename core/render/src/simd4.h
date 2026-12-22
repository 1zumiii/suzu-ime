#pragma once

// 四路单精度向量的最小封装：x86 用 SSE2（基线指令集），arm64 用 NEON，其余平台逐元素计算。
// 只含 IEEE 精确运算（不用近似倒数、不用融合乘加），各平台结果一致。

#include <cmath>
#include <cstdint>

#if defined(_M_X64) || defined(__SSE2__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define SUZU_SIMD_SSE2 1
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#define SUZU_SIMD_NEON 1
#include <arm_neon.h>
#endif

namespace suzu::render {

#if defined(SUZU_SIMD_SSE2)
struct F4 {
  __m128 v;
  F4(__m128 x) noexcept : v(x) {}
  F4(float x) noexcept : v(_mm_set1_ps(x)) {}
  static F4 Load(const float* p) noexcept { return _mm_loadu_ps(p); }
  static F4 FromInt(const int32_t* p) noexcept {
    return _mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)));
  }
  void Store(float* p) const noexcept { _mm_storeu_ps(p, v); }
  void StoreInt(int32_t* p) const noexcept { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_cvttps_epi32(v)); }
};
inline F4 operator+(F4 a, F4 b) noexcept { return _mm_add_ps(a.v, b.v); }
inline F4 operator-(F4 a, F4 b) noexcept { return _mm_sub_ps(a.v, b.v); }
inline F4 operator*(F4 a, F4 b) noexcept { return _mm_mul_ps(a.v, b.v); }
inline F4 operator/(F4 a, F4 b) noexcept { return _mm_div_ps(a.v, b.v); }
inline F4 Min(F4 a, F4 b) noexcept { return _mm_min_ps(a.v, b.v); }
inline F4 Max(F4 a, F4 b) noexcept { return _mm_max_ps(a.v, b.v); }
inline F4 Sqrt(F4 a) noexcept { return _mm_sqrt_ps(a.v); }
// a > b ? x : y
inline F4 SelectGt(F4 a, F4 b, F4 x, F4 y) noexcept {
  const __m128 m = _mm_cmpgt_ps(a.v, b.v);
  return _mm_or_ps(_mm_and_ps(m, x.v), _mm_andnot_ps(m, y.v));
}
inline bool AnyGt(F4 a, F4 b) noexcept { return _mm_movemask_ps(_mm_cmpgt_ps(a.v, b.v)) != 0; }
#elif defined(SUZU_SIMD_NEON)
struct F4 {
  float32x4_t v;
  F4(float32x4_t x) noexcept : v(x) {}
  F4(float x) noexcept : v(vdupq_n_f32(x)) {}
  static F4 Load(const float* p) noexcept { return vld1q_f32(p); }
  static F4 FromInt(const int32_t* p) noexcept { return vcvtq_f32_s32(vld1q_s32(p)); }
  void Store(float* p) const noexcept { vst1q_f32(p, v); }
  void StoreInt(int32_t* p) const noexcept { vst1q_s32(p, vcvtq_s32_f32(v)); }
};
inline F4 operator+(F4 a, F4 b) noexcept { return vaddq_f32(a.v, b.v); }
inline F4 operator-(F4 a, F4 b) noexcept { return vsubq_f32(a.v, b.v); }
inline F4 operator*(F4 a, F4 b) noexcept { return vmulq_f32(a.v, b.v); }
inline F4 operator/(F4 a, F4 b) noexcept { return vdivq_f32(a.v, b.v); }
inline F4 Min(F4 a, F4 b) noexcept { return vminq_f32(a.v, b.v); }
inline F4 Max(F4 a, F4 b) noexcept { return vmaxq_f32(a.v, b.v); }
inline F4 Sqrt(F4 a) noexcept { return vsqrtq_f32(a.v); }
inline F4 SelectGt(F4 a, F4 b, F4 x, F4 y) noexcept { return vbslq_f32(vcgtq_f32(a.v, b.v), x.v, y.v); }
inline bool AnyGt(F4 a, F4 b) noexcept { return vmaxvq_u32(vcgtq_f32(a.v, b.v)) != 0; }
#else
struct F4 {
  float v[4];
  F4() noexcept : v{0, 0, 0, 0} {}
  F4(float x) noexcept : v{x, x, x, x} {}
  static F4 Load(const float* p) noexcept {
    F4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = p[i];
    return r;
  }
  static F4 FromInt(const int32_t* p) noexcept {
    F4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = static_cast<float>(p[i]);
    return r;
  }
  void Store(float* p) const noexcept {
    for (int i = 0; i < 4; ++i) p[i] = v[i];
  }
  void StoreInt(int32_t* p) const noexcept {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<int32_t>(v[i]);
  }
};
template <class Fn>
inline F4 Map(const F4& a, const F4& b, Fn fn) noexcept {
  F4 r;
  for (int i = 0; i < 4; ++i) r.v[i] = fn(a.v[i], b.v[i]);
  return r;
}
inline F4 operator+(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x + y; }); }
inline F4 operator-(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x - y; }); }
inline F4 operator*(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x * y; }); }
inline F4 operator/(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x / y; }); }
inline F4 Min(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x < y ? x : y; }); }
inline F4 Max(F4 a, F4 b) noexcept { return Map(a, b, [](float x, float y) { return x > y ? x : y; }); }
inline F4 Sqrt(F4 a) noexcept { return Map(a, a, [](float x, float) { return std::sqrt(x); }); }
inline F4 SelectGt(F4 a, F4 b, F4 x, F4 y) noexcept {
  F4 r;
  for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] > b.v[i] ? x.v[i] : y.v[i];
  return r;
}
inline bool AnyGt(F4 a, F4 b) noexcept {
  return a.v[0] > b.v[0] || a.v[1] > b.v[1] || a.v[2] > b.v[2] || a.v[3] > b.v[3];
}
#endif

inline F4 Abs(F4 v) noexcept { return Max(v, F4(0.0f) - v); }
inline F4 Clamp(F4 v, F4 lo, F4 hi) noexcept { return Min(Max(v, lo), hi); }

}  // namespace suzu::render
