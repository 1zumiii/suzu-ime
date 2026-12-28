// Vulkan 后端：与 native/engine.cpp 相同的前向计算，放在显卡上，结果与 CPU 逐位相同。只在 SUZU_VULKAN 构建里编译。
//
// 命令缓冲每个解码器只录制一次，批大小通过间接派发传入，所以不会因为新的批大小重新编译或录制。
// KV 的布局与 CPU 相同，切换时直接拷贝。Vulkan 在运行时加载，没有它的机器上创建失败，继续用 CPU。
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "infer/cells.h"
#include "infer/infer.h"
#include "infer/native/model.h"

namespace suzu::nn {

struct VulkanModel {
    const infer::Meta * meta = nullptr;
    const ModelSource * source = nullptr;
    std::vector<const LayerSource *> layers;
};

class VulkanDecoder {
public:
    virtual ~VulkanDecoder() = default;
    virtual const std::string & device() const = 0;
    virtual bool discrete() const = 0;            // 独立显卡
    // 失败（超时、设备丢失）后不能再用
    virtual bool compute(const infer::Batch & batch, const Placement & place, std::atomic<uint64_t> * beats) = 0;
    virtual const float * logits() const = 0;     // 每个输出一行，行宽 stride()
    virtual int stride() const = 0;
    // 用 CPU 会话的 KV 填前 cells 格
    virtual bool load_kv(const half * kv, int cells) = 0;
    // 反过来，把前 cells 格写回 CPU 会话的 KV
    virtual bool save_kv(half * kv, int cells) = 0;
};

// 有没有能用的显卡
bool vulkan_available();

// index：第几个显卡（按驱动给出的顺序）；-1 为自动，独立显卡优先
std::unique_ptr<VulkanDecoder> new_vulkan_decoder(const VulkanModel & model, int cells, int max_batch, int index, std::string * err);

// 在后台释放：CPU 满载时驱动销毁设备要几秒，不能让推理线程等。
// source 是解码器用的权重，留到释放完：显存里的权重按它的地址查重，提前放掉会让地址被别的模型用上
void release_in_background(std::unique_ptr<VulkanDecoder> decoder, std::shared_ptr<const void> source);

}  // namespace suzu::nn
