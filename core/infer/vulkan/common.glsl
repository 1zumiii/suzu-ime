// 各着色器共用。运算顺序与 native/float_ops.inl、kernels_scalar.cpp 相同，分数才对得上 CPU。
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_integer_dot_product : require
#extension GL_EXT_control_flow_attributes : require

layout(local_size_x = 64) in;

layout(buffer_reference, scalar, buffer_reference_align = 4) buffer Floats { float v[]; };
layout(buffer_reference, scalar, buffer_reference_align = 4) buffer Uints { uint v[]; };

const uint kWidth = 768, kHeadDim = 64;

// Vulkan 的除法与开方允许 2.5 ulp 误差，量化时的舍入会把它放大。用一次残差修正到正确舍入，与 CPU 一致
float div(float a, float b) {
    precise float y = 1.0 / b;
    precise float q = a * y;
    precise float r = fma(-q, b, a);
    return fma(r, y, q);
}

float root(float x) {
    precise float s = sqrt(x);
    precise float r = fma(-s, s, x);
    return fma(r, 0.5 / s, s);
}

float vexp(float x) {
    x = clamp(x, -87.0, 88.0);
    precise const float r = 12582912.0;                       // 0x1.8p23
    precise float z = fma(x, 1.44269502162933349609375, r);   // 0x1.715476p+0
    precise float n = z - r;
    precise float b = fma(-n, 1.42860676533018704504e-06, fma(-n, 0.693145751953125, x));
    float k = uintBitsToFloat((floatBitsToUint(z) << 23) + 0x3f800000u);
    precise float u = b * b;
    precise float p = fma(fma(0.00824739038944244384766, b, 0.041899766772985458374), u,
                          fma(0.16668395698070526123, b, 0.499991267919540405273));
    precise float j = fma(p, u, 0.99999940395355224609 * b);
    return fma(j, k, k);
}

// 就近舍入到偶数。packHalf2x16 的舍入方式规范没有规定
uint to_half(float f) {
    uint x = floatBitsToUint(f), sign = (x >> 16) & 0x8000u;
    x &= 0x7fffffffu;
    if (x >= 0x477ff000u) return sign | 0x7c00u;
    if (x < 0x38800000u) return sign | uint(roundEven(uintBitsToFloat(x) * 16777216.0));
    uint r = x + 0xfffu + ((x >> 13) & 1u);
    return sign | ((r - 0x38000000u) >> 13);
}

// 一块激活的缩放系数：最大绝对值 / 127，舍入到 fp16
float block_scale(float m) { return unpackHalf2x16(to_half(div(m, 127.0))).x; }

uint pack4(vec4 x, float id) {
    ivec4 q = ivec4(roundEven(x * id)) & 255;
    return uint(q.x | q.y << 8 | q.z << 16 | q.w << 24);
}
