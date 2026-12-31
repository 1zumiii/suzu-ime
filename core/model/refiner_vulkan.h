// 精排模型的显卡版：与 refiner_engine.cpp 相同的计算，结果与 CPU 逐位相同。只在 SUZU_VULKAN 构建里编译。
// 记忆放在显存里，在 CPU 与显卡之间切换时用 upload、download 搬运。
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "model/refiner_weights.h"

namespace suzu::refiner_detail {

class RefinerGpu {
public:
    virtual ~RefinerGpu() = default;
    virtual const std::string & device() const = 0;
    virtual bool discrete() const = 0;

    // 一批要算的行。格子编号：小于 start 的在记忆里，其余是这一批的行；par 是每格的上一格，-1 为没有
    struct Rows {
        int start = 0, ctx = 0, n = 0;   // 前 ctx 行是上文，算完存进记忆
        const int * ids = nullptr;       // [n]
        const int * par = nullptr;       // [start + n]
        const int * need = nullptr;      // [n_need] 要输出的格子
        int n_need = 0;
        bool zero = true;                // 还没有折叠过
    };
    // 失败（超时、设备丢失）后不能再用
    virtual bool step(const Rows & rows, std::atomic<uint64_t> * beats) = 0;
    virtual const float * logits() const = 0;   // [n_need][kVocab]
    // 把最早的 n 格未折叠的并进累计。hist 是它们之前有效的格数
    virtual bool fold(int n, int hist, bool zero, std::atomic<uint64_t> * beats) = 0;

    // CPU 一侧的记忆，布局见 RefinerImpl
    struct Memory { float * k, * r, * pre, * decay, * hidden, * sum; };
    virtual bool upload(const Memory & m, int slots) = 0;     // 前 slots 格与累计
    virtual bool download(const Memory & m, int slots) = 0;
};

// index：第几个显卡；-1 为自动。w 只在创建时使用
std::unique_ptr<RefinerGpu> new_refiner_gpu(const RefinerWeights & w, int lanes, int index, std::string * err);

}  // namespace suzu::refiner_detail
