// 模型文件里的张量，已核对过形状。结构见 engine.cpp 开头。指针指向映射的文件，与权重对象同寿命
#pragma once

#include "infer/native/kernels.h"

namespace suzu::nn {

struct LayerSource {
    const float *norm1_w, *norm1_b, *norm2_w, *norm2_b;
    const float *qkv_b, *out_b, *up_b, *down_b;
    const Q8Block *qkv_w, *out_w, *up_w, *down_w;
};

struct ModelSource {
    bool diff = false;          // 差分注意力（Pleroma）
    int q_dim = 0;              // Q 的总宽：768 或 1536
    int qkv_rows = 0;
    float eps = 0;
    const Q8Block * tok = nullptr;
    const float *pos = nullptr, *norm_w = nullptr, *norm_b = nullptr;
};

}  // namespace suzu::nn
