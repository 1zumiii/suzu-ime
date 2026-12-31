// 原生引擎的计算内核表。只覆盖 Suzu 两代模型用到的运算：
// Q8_0 权重 × 动态量化的激活、层归一化、GELU、单头注意力、词嵌入展开、log-softmax 的归一化项。
//
// 权重按“组”重排，一组是 lanes 个输出通道；激活按行量化，每 32 个数一个缩放系数（与 ggml 的 Q8_0 相同，
// 系数先舍入到 fp16）。每一行的结果只由这一行的输入决定，与批次大小、线程数、所在位置无关，所以
// 同样的上文与候选无论怎样合批，分数逐位相同。浮点部分只用 IEEE 加减乘与 FMA，各指令集逐位相同。
#pragma once

#include <cstddef>
#include <cstdint>

namespace suzu::nn {

using half = uint16_t;
constexpr int kBlock = 32;      // Q8_0 的块长
constexpr int kHeadDim = 64;    // 两代模型的头宽都是 64
constexpr int kMaxTile = 8;     // matmul 一次最多处理的行数

struct Q8Block {                // GGUF 里 Q8_0 的存储格式
    half d;
    int8_t q[kBlock];
};
static_assert(sizeof(Q8Block) == 34);

struct Kernels {
    const char * name;
    int lanes;                  // 一组的输出通道数
    int64_t cache_tag;          // 重排缓存里区分布局
    size_t block_bytes;         // 一组里每个块占的字节数

    // 重排 lanes 行权重（每行 blocks 块）
    void (*pack)(const Q8Block * const * rows, int blocks, void * group);
    // out[r][0..lanes) = 权重组 × 激活行 r + bias；rows 为 1..kMaxTile。bias 可为空
    void (*matmul)(const void * group, int blocks, const uint8_t * q, const float * d, int rows,
                   const float * bias, float * out, int out_stride);
    // 量化 blocks 块激活
    void (*quantize)(const float * x, int blocks, uint8_t * q, float * d);

    // out = norm(x) * w + b
    void (*norm)(const float * x, const float * w, const float * b, float eps, int n, float * out);
    void (*add)(float * y, const float * x, int n);                                   // y += x
    void (*embed)(const Q8Block * row, const float * pos, int n, float * out);
    void (*gelu)(float * x, int n);
    void (*to_half)(const float * x, int n, half * out);
    // 单头注意力：k、v 是这个头的 [格][64]，cells 是按位置排好的 n 个格子。scratch 至少 n + 8 个 float
    void (*attend)(const float * q, const half * k, const half * v, const int32_t * cells, int n, float * scratch,
                   float * out);
    void (*diff)(const float * a, const float * b, float lam, float * out);           // out = a - sigmoid(lam) * b
    void (*normalizer)(const float * x, int n, float * peak, double * lse);
};

// 当前 CPU 可用的最快内核。环境变量 SUZU_KERNEL 可指定（avx512vnni、avxvnni、avx2、i8mm、neon、scalar），不支持时忽略
const Kernels & best_kernels();
// 按名字取，这台机器不支持时返回空（测试用）
const Kernels * find_kernels(const char * name);

extern const Kernels kScalarKernels;
#if defined(__x86_64__) || defined(_M_X64)
extern const Kernels kAvx2Kernels, kAvxVnniKernels, kAvx512Kernels;
#elif defined(__aarch64__) && defined(__ARM_FEATURE_DOTPROD)
extern const Kernels kNeonKernels;
#endif

}  // namespace suzu::nn
