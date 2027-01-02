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
// 四个 8 位像素拆成四个通道，[0, 255]
inline void Unpack(const uint8_t* p, F4& c0, F4& c1, F4& c2, F4& c3) noexcept {
  const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), low = _mm_set1_epi32(0xFF);
  c0 = _mm_cvtepi32_ps(_mm_and_si128(v, low)), c1 = _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(v, 8), low));
  c2 = _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(v, 16), low)), c3 = _mm_cvtepi32_ps(_mm_srli_epi32(v, 24));
}
// 反过来，小数部分舍去。各通道要在 [0, 256) 里
inline void Pack(F4 c0, F4 c1, F4 c2, F4 c3, uint8_t* p) noexcept {
  const __m128i a = _mm_or_si128(_mm_cvttps_epi32(c0.v), _mm_slli_epi32(_mm_cvttps_epi32(c1.v), 8));
  const __m128i b = _mm_or_si128(_mm_slli_epi32(_mm_cvttps_epi32(c2.v), 16), _mm_slli_epi32(_mm_cvttps_epi32(c3.v), 24));
  _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_or_si128(a, b));
}
// 四行四列转置
inline void Turn(F4& a, F4& b, F4& c, F4& d) noexcept { _MM_TRANSPOSE4_PS(a.v, b.v, c.v, d.v); }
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
inline void Unpack(const uint8_t* p, F4& c0, F4& c1, F4& c2, F4& c3) noexcept {
  const uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(p)), low = vdupq_n_u32(0xFF);
  c0 = vcvtq_f32_u32(vandq_u32(v, low)), c1 = vcvtq_f32_u32(vandq_u32(vshrq_n_u32(v, 8), low));
  c2 = vcvtq_f32_u32(vandq_u32(vshrq_n_u32(v, 16), low)), c3 = vcvtq_f32_u32(vshrq_n_u32(v, 24));
}
inline void Pack(F4 c0, F4 c1, F4 c2, F4 c3, uint8_t* p) noexcept {
  const uint32x4_t a = vorrq_u32(vcvtq_u32_f32(c0.v), vshlq_n_u32(vcvtq_u32_f32(c1.v), 8));
  const uint32x4_t b = vorrq_u32(vshlq_n_u32(vcvtq_u32_f32(c2.v), 16), vshlq_n_u32(vcvtq_u32_f32(c3.v), 24));
  vst1q_u8(p, vreinterpretq_u8_u32(vorrq_u32(a, b)));
}
inline void Turn(F4& a, F4& b, F4& c, F4& d) noexcept {
  const float32x4x2_t x = vtrnq_f32(a.v, b.v), y = vtrnq_f32(c.v, d.v);
  a.v = vcombine_f32(vget_low_f32(x.val[0]), vget_low_f32(y.val[0])), b.v = vcombine_f32(vget_low_f32(x.val[1]), vget_low_f32(y.val[1]));
  c.v = vcombine_f32(vget_high_f32(x.val[0]), vget_high_f32(y.val[0])), d.v = vcombine_f32(vget_high_f32(x.val[1]), vget_high_f32(y.val[1]));
}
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
inline void Unpack(const uint8_t* p, F4& c0, F4& c1, F4& c2, F4& c3) noexcept {
  for (int i = 0; i < 4; ++i, p += 4) c0.v[i] = p[0], c1.v[i] = p[1], c2.v[i] = p[2], c3.v[i] = p[3];
}
inline void Pack(F4 c0, F4 c1, F4 c2, F4 c3, uint8_t* p) noexcept {
  for (int i = 0; i < 4; ++i, p += 4) p[0] = static_cast<uint8_t>(c0.v[i]), p[1] = static_cast<uint8_t>(c1.v[i]), p[2] = static_cast<uint8_t>(c2.v[i]), p[3] = static_cast<uint8_t>(c3.v[i]);
}
inline void Turn(F4& a, F4& b, F4& c, F4& d) noexcept {
  const F4 m[4] = {a, b, c, d};
  for (int i = 0; i < 4; ++i) a.v[i] = m[i].v[0], b.v[i] = m[i].v[1], c.v[i] = m[i].v[2], d.v[i] = m[i].v[3];
}
#endif

inline F4 Abs(F4 v) noexcept { return Max(v, F4(0.0f) - v); }
// 舍去小数部分，只用于不太大的数
inline F4 Whole(F4 v) noexcept {
  int32_t i[4];
  v.StoreInt(i);
  return F4::FromInt(i);
}
inline F4 Clamp(F4 v, F4 lo, F4 hi) noexcept { return Min(Max(v, lo), hi); }
// 四个下标各查一次表，下标的小数部分舍去
inline F4 Lookup(const float* table, F4 at) noexcept {
  int32_t i[4];
  at.StoreInt(i);
  const float v[4] = {table[i[0]], table[i[1]], table[i[2]], table[i[3]]};
  return F4::Load(v);
}

}  // namespace suzu::render
