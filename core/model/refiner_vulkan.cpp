#include "model/refiner_vulkan.h"

#include <algorithm>
#include <vector>

#include "infer/vulkan/vulkan_device.h"

namespace suzu::refiner_detail {
namespace {

using namespace nn;

const uint32_t kNormSpv[] =
#include "refiner_norm.spv.inc"
    ;
const uint32_t kConvSpv[] =
#include "refiner_conv.spv.inc"
    ;
const uint32_t kAttendSpv[] =
#include "refiner_attend.spv.inc"
    ;
const uint32_t kGateSpv[] =
#include "refiner_gate.spv.inc"
    ;
const uint32_t kMemorySpv[] =
#include "refiner_memory.spv.inc"
    ;

constexpr size_t kGpuSlots = kPersist + kBatch;
constexpr size_t kF = sizeof(float);

// 输入缓冲的分区（按 uint 计），与 refiner.glsl 一致
struct In {
    enum : size_t { Zero = 0, FoldRows = 1, Ids = 16, Anc = 112, PathBegin = 496, Steps = 592, Order = 688, Branch = 784,
                    Need = 896, Commit = 1008, FoldSlot = 1104, FoldParent = 1168, Path = 1232 };
};
constexpr size_t kMaxPath = kBatch * (kGpuSlots + 2);
constexpr uint32_t kNone = 0xffffffffu;
static_assert(kBatch == 96 && kPersist == 67 && kTail == 64);

// 与 *.comp 里的 Push 逐字段对应（scalar 布局）
using Addr = VkDeviceAddress;
struct NormPush { Addr info, x, w, dst_q, dst_d, dst, tok, tok_scale; uint32_t keep; };
struct ConvPush { Addr info, pre, conv, gate_w, h, q, k, r, lb; };
struct AttendPush { Addr info, pre, q, k, r, decay, lb, sum, norm, dst_q, dst_d; uint32_t first; };
struct GatePush { Addr src, dst_q, dst_d; };
struct MemoryPush { Addr info, pre, k, r, decay, hidden, sum; };

class Gpu final : public RefinerGpu {
public:
    ~Gpu() override {
        if (!d_) return;
        if (pending_) d_->vkWaitForFences(d_->dev, 1, &fence_, VK_TRUE, ~0ull);
        if (fence_) d_->vkDestroyFence(d_->dev, fence_, nullptr);
        if (pool_) d_->vkDestroyCommandPool(d_->dev, pool_, nullptr);
        for (auto p : {norm_, embed_, pick_, conv_, attend_, gate_, store_, fold_})
            if (p) d_->vkDestroyPipeline(d_->dev, p, nullptr);
    }

    bool init(const RefinerWeights & w, int lanes, int index, std::string * err) {
        auto fail = [&](const char * why) { if (err && err->empty()) *err = why; return false; };
        d_ = VulkanDevice::get(index, err);
        if (!d_) return fail("vulkan: no device");
        queue_ = &d_->next_queue();
        const auto make = [&](const uint32_t * code, size_t bytes, uint32_t mode, VkPipeline * out) {
            return d_->make_pipeline(code, bytes, mode, out);
        };
        if (!make(kNormSpv, sizeof kNormSpv, 0, &norm_) || !make(kNormSpv, sizeof kNormSpv, 1, &embed_) ||
            !make(kNormSpv, sizeof kNormSpv, 2, &pick_) || !make(kConvSpv, sizeof kConvSpv, 0, &conv_) ||
            !make(kAttendSpv, sizeof kAttendSpv, 0, &attend_) || !make(kGateSpv, sizeof kGateSpv, 0, &gate_) ||
            !make(kMemorySpv, sizeof kMemorySpv, 0, &store_) || !make(kMemorySpv, sizeof kMemorySpv, 1, &fold_))
            return fail("vulkan: cannot create pipelines");
        if (!upload_weights(w, lanes)) return fail("vulkan: cannot upload weights");
        return record(w) || fail("vulkan: cannot create context");
    }

    const std::string & device() const override { return d_->name; }
    bool discrete() const override { return d_->discrete; }
    const float * logits() const override { return out_.at<float>(0); }

    bool step(const Rows & a, std::atomic<uint64_t> * beats) override {
        if (pending_ || a.n < 0 || a.n > kBatch || a.n_need > kBatch + 1 || a.start + a.ctx > kPersist) return false;
        auto * in = in_.at<uint32_t>(0);
        in[In::Zero] = a.zero;
        const auto phys = [&](int slot) { return (uint32_t)(slot < a.start ? ring(slot) : kPersist + slot - a.start); };

        // 分支：上文是第 0 条；候选按从上文分出去的第一个字各成一条
        std::vector<int> branch((size_t)a.n, 0);
        int branches = 0;
        size_t path = 0;
        for (int i = 0; i < a.n; i++) {
            const int slot = a.start + i, p = a.par[slot];
            in[In::Ids + (size_t)i] = (uint32_t)a.ids[i];
            for (int t = 0, j = slot; t < 4; t++) {
                in[In::Anc + (size_t)i * 4 + t] = j >= 0 ? phys(j) : kNone;
                if (j >= 0) j = a.par[j];
            }
            if (i >= a.ctx) branch[(size_t)i] = p < a.start + a.ctx ? ++branches : branch[(size_t)(p - a.start)];
            in[In::PathBegin + (size_t)i] = (uint32_t)path;
            if (p < 0) { in[In::Steps + (size_t)i] = kNone; continue; }
            uint32_t steps = 0;
            in[In::Path + path++] = phys(p);
            for (int j = p; j >= kHist && a.par[j] >= 0; j = a.par[j], steps++) {
                if (path >= kMaxPath) return false;
                in[In::Path + path++] = phys(a.par[j]);
            }
            in[In::Steps + (size_t)i] = steps;
        }
        size_t at = 0;
        for (int b = 0; b <= branches; b++) {
            in[In::Branch + (size_t)b] = (uint32_t)at;
            for (int i = 0; i < a.n; i++) if (branch[(size_t)i] == b) in[In::Order + at++] = (uint32_t)i;
        }
        in[In::Branch + (size_t)branches + 1] = (uint32_t)at;
        for (int i = 0; i < a.n_need; i++) in[In::Need + (size_t)i] = phys(a.need[i]);
        for (int i = 0; i < a.ctx; i++) in[In::Commit + (size_t)i] = (uint32_t)ring(a.start + i);

        auto * args = in_.at<VkDispatchIndirectCommand>(args_);
        for (size_t i = 0; i < steps_.size(); i++) {
            const uint32_t g = steps_[i].groups;
            switch (steps_[i].by) {
                case By::Rows: args[i] = {(uint32_t)a.n, 1, 1}; break;
                case By::GroupRows: args[i] = {g, (uint32_t)a.n, 1}; break;
                case By::Need: args[i] = {(uint32_t)a.n_need, 1, 1}; break;
                case By::GroupNeed: args[i] = {g, (uint32_t)a.n_need, 1}; break;
                case By::Context: args[i] = {g, a.ctx ? 1u : 0u, 1}; break;
                case By::Branches: args[i] = {g, (uint32_t)branches, 1}; break;
                case By::Store: args[i] = {(uint32_t)a.ctx, g, 1}; break;
            }
        }
        const VkCommandBuffer cbs[2] = {a.n ? layers_cb_ : head_cb_, head_cb_};
        return submit(cbs, a.n && a.n_need ? 2 : 1, beats);
    }

    bool fold(int n, int hist, bool zero, std::atomic<uint64_t> * beats) override {
        if (pending_ || n < 1 || n > kTail) return false;
        auto * in = in_.at<uint32_t>(0);
        in[In::Zero] = zero;
        in[In::FoldRows] = (uint32_t)n;
        for (int i = 0; i < n; i++) {
            const int slot = kHist + i;
            in[In::FoldSlot + (size_t)i] = (uint32_t)ring(slot);
            in[In::FoldParent + (size_t)i] = slot - 1 >= kHist - hist ? (uint32_t)ring(slot - 1) : kNone;
        }
        if (!submit(&fold_cb_, 1, beats)) return false;
        base_ = (base_ + n) % kPersist;      // 格子不搬动，只挪起点
        return true;
    }

    bool upload(const Memory & m, int slots) override { base_ = 0; return copy(m, slots, true); }
    bool download(const Memory & m, int slots) override { return copy(m, slots, false); }

private:
    enum class By { Rows, GroupRows, Need, GroupNeed, Context, Branches, Store };
    struct Step { By by; uint32_t groups; };

    int ring(int slot) const { return (base_ + slot) % kPersist; }

    bool upload_weights(const RefinerWeights & w, int lanes) {
        const size_t small = (w.small_params.size() + 15) / 16 * 16;
        size_t bytes = (small + kDim) * kF;               // 末尾 kDim 个 0 当作没有偏置
        const auto size = [](const PackedMatrix & m) { return (size_t)(m.rows / nn::kLanes) * m.blocks * 9 * nn::kLanes * 4; };
        bytes += size(w.head);
        for (const auto & l : w.layers) for (const auto * m : {&l.proj, &l.o, &l.gate_up, &l.down}) bytes += size(*m);
        GpuBuffer staging;
        if (!weights_.allocate(d_, bytes, {kLocal}) || !staging.allocate(d_, bytes, {kCached, kHost})) return false;
        std::memset(staging.host, 0, (small + kDim) * kF);
        std::memcpy(staging.host, w.small_params.data(), w.small_params.size() * kF);
        zeros_ = weights_.addr + small * kF;
        size_t at = (small + kDim) * kF;

        // CPU 的权重已按 lanes 个输出一组交错，拼成 64 个一组。八列与十六列两种布局见 kernels_x86.cpp
        const auto matrix = [&](const PackedMatrix & m) {
            GpuMatrix g;
            g.blocks = m.blocks;
            g.groups = m.rows / nn::kLanes;
            const size_t n = (size_t)g.groups * g.blocks;
            g.w = weights_.addr + at;
            g.scale = g.w + n * 8 * nn::kLanes * 4;
            auto * q = staging.at<char>(at);
            auto * s = reinterpret_cast<float *>(q + n * 8 * nn::kLanes * 4);
            const size_t block = m.group_bytes / (size_t)m.blocks, d_at = lanes == 16 ? 512 : 0, q_at = lanes == 16 ? 0 : 16;
            for (int gi = 0; gi < g.groups; gi++)
                for (int b = 0; b < g.blocks; b++, q += 8 * nn::kLanes * 4, s += nn::kLanes)
                    for (int part = 0; part < nn::kLanes / lanes; part++) {
                        const char * src = static_cast<const char *>(m.group(gi * (nn::kLanes / lanes) + part)) + b * block;
                        for (int k = 0; k < 8; k++)
                            std::memcpy(q + (k * nn::kLanes + part * lanes) * 4, src + q_at + (size_t)k * lanes * 4, (size_t)lanes * 4);
                        for (int i = 0; i < lanes; i++) {
                            half h;
                            std::memcpy(&h, src + d_at + (size_t)i * 2, 2);
                            s[part * lanes + i] = half_to_float(h);
                        }
                    }
            at += n * 9 * nn::kLanes * 4;
            return g;
        };
        head_ = matrix(w.head);
        for (int l = 0; l < kLayers; l++) {
            const auto & s = w.layers[l];
            m_[l] = {matrix(s.proj), matrix(s.o), matrix(s.gate_up), matrix(s.down)};
        }
        return run_once(*d_, [&](VkCommandBuffer cb) {
            const VkBufferCopy c{0, 0, bytes};
            d_->vkCmdCopyBuffer(cb, staging.buf, weights_.buf, 1, &c);
        });
    }

    bool record(const RefinerWeights & w) {
        args_ = (In::Path + kMaxPath) * 4;
        if (!in_.allocate(d_, args_ + (kLayers * 10 + 8) * sizeof(VkDispatchIndirectCommand), {kLocal | kHost, kHost}) ||
            !out_.allocate(d_, (size_t)(kBatch + 1) * kVocab * kF, {kCached, kHost})) return false;

        size_t bytes = 0;
        const auto local = [&](size_t n) { const size_t o = bytes; bytes += (n + 63) & ~(size_t)63; return o; };
        pre_ = local(kLayers * kGpuSlots * kProjRows * kF);
        k_ = local(kLayers * kGpuSlots * kDim * kF);
        r_ = local(kLayers * kGpuSlots * kDim * kF);
        decay_ = local(kLayers * kGpuSlots * kHeads * kF);
        hidden_ = local(kGpuSlots * kDim * kF);
        sum_ = local((size_t)kLayers * kHeads * kHead * kHead * kF);
        const size_t q = local(kBatch * kFfn), qd = local(kBatch * kFfn / kBlock * kF), h = local(kBatch * kDim * kF);
        const size_t qq = local(kBatch * kDim * kF), lb = local(kBatch * 2 * kHeads * kF), gu = local(kBatch * kGateUpRows * kF);
        const size_t hq = local((kBatch + 1) * kDim), hd = local((kBatch + 1) * kDim / kBlock * kF);
        if (!mem_.allocate(d_, bytes, {kLocal})) return false;

        const VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, d_->family};
        if (d_->vkCreateCommandPool(d_->dev, &pc, nullptr, &pool_) != VK_SUCCESS) return false;
        const VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 3};
        const VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkCommandBuffer cbs[3];
        if (d_->vkAllocateCommandBuffers(d_->dev, &ca, cbs) != VK_SUCCESS ||
            d_->vkCreateFence(d_->dev, &fc, nullptr, &fence_) != VK_SUCCESS) return false;
        layers_cb_ = cbs[0]; head_cb_ = cbs[1]; fold_cb_ = cbs[2];

        const Addr g = mem_.addr, in = in_.addr, x = g + hidden_ + kPersist * kDim * kF;   // 残差就放在最后要留的位置
        const auto param = [&](const float * p) { return weights_.addr + (size_t)(p - w.small_params.data()) * kF; };
        const auto matmul = [&](VkPipeline p, const GpuMatrix & a, Addr src_q, Addr src_d, Addr dst, int stride, By by) {
            MatmulPush push{};
            push.w = a.w; push.scale = a.scale; push.bias = zeros_; push.q = src_q; push.d = src_d;
            push.src = push.dst = dst;
            push.blocks = (uint32_t)a.blocks;
            push.stride = (uint32_t)stride;
            dispatch(p, push, by, a.groups);
        };
        const MemoryPush memory{in, g + pre_, g + k_, g + r_, g + decay_, g + hidden_, g + sum_};

        begin(layers_cb_);
        for (int l = 0; l < kLayers; l++) {
            const auto & s = w.layers[l];
            const Addr pre = g + pre_ + l * kGpuSlots * kProjRows * kF, k = g + k_ + l * kGpuSlots * kDim * kF,
                       r = g + r_ + l * kGpuSlots * kDim * kF, decay = g + decay_ + l * kGpuSlots * kHeads * kF;
            dispatch(l ? norm_ : embed_, NormPush{in, x, param(s.norm1), g + q, g + qd, g + h, head_.w, head_.scale, 1}, By::Rows);
            matmul(d_->head, m_[l].proj, g + q, g + qd, pre + kPersist * kProjRows * kF, kProjRows, By::GroupRows);
            dispatch(conv_, ConvPush{in, pre, param(s.conv_w[0]), param(s.beta_w), g + h, g + qq, k, r, g + lb}, By::Rows);
            AttendPush a{in, pre, g + qq, k, r, decay, g + lb, g + sum_ + (size_t)l * kHeads * kHead * kHead * kF,
                         param(s.out_norm), g + q, g + qd, 0};
            dispatch(attend_, a, By::Context, kHeads);
            a.first = 1;
            dispatch(attend_, a, By::Branches, kHeads);
            matmul(d_->add, m_[l].o, g + q, g + qd, x, kDim, By::GroupRows);
            dispatch(norm_, NormPush{in, x, param(s.norm2), g + q, g + qd, 0, 0, 0, 0}, By::Rows);
            matmul(d_->head, m_[l].gate_up, g + q, g + qd, g + gu, kGateUpRows, By::GroupRows);
            dispatch(gate_, GatePush{g + gu, g + q, g + qd}, By::Rows);
            matmul(d_->add, m_[l].down, g + q, g + qd, x, kDim, By::GroupRows);
        }
        dispatch(store_, memory, By::Store, kLayers);
        if (!end()) return false;

        begin(head_cb_);
        dispatch(pick_, NormPush{in, g + hidden_, param(w.norm), g + hq, g + hd, 0, 0, 0, 0}, By::Need);
        matmul(d_->head, head_, g + hq, g + hd, out_.addr, kVocab, By::GroupNeed);
        if (!end()) return false;

        begin(fold_cb_);
        bind(fold_, memory);
        d_->vkCmdDispatch(cb_, kHeads, kLayers, 1);
        barrier();
        return end();
    }

    void begin(VkCommandBuffer cb) {
        cb_ = cb;
        const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        d_->vkBeginCommandBuffer(cb_, &bi);
    }
    bool end() {
        const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        d_->vkCmdPipelineBarrier(cb_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        return d_->vkEndCommandBuffer(cb_) == VK_SUCCESS;
    }
    void barrier() {
        const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
        d_->vkCmdPipelineBarrier(cb_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    template<class P> void bind(VkPipeline p, const P & push) {
        static_assert(sizeof(P) <= 128);
        d_->vkCmdBindPipeline(cb_, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        d_->vkCmdPushConstants(cb_, d_->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
    }
    template<class P> void dispatch(VkPipeline p, const P & push, By by, int groups = 0) {
        bind(p, push);
        d_->vkCmdDispatchIndirect(cb_, in_.buf, args_ + steps_.size() * sizeof(VkDispatchIndirectCommand));
        steps_.push_back({by, (uint32_t)groups});
        barrier();
    }

    bool submit(const VkCommandBuffer * cbs, uint32_t n, std::atomic<uint64_t> * beats) {
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = n;
        si.pCommandBuffers = cbs;
        d_->vkResetFences(d_->dev, 1, &fence_);
        VkResult r;
        {
            std::lock_guard<std::mutex> lk(queue_->mu);
            r = d_->vkQueueSubmit(queue_->q, 1, &si, fence_);
        }
        if (r != VK_SUCCESS) return false;
        r = wait_fence(*d_, fence_, beats);
        pending_ = r == VK_TIMEOUT;
        return r == VK_SUCCESS;
    }

    bool copy(const Memory & m, int slots, bool to_gpu) {
        if (pending_ || slots < 0 || slots > kPersist) return false;
        const size_t sum = (size_t)kLayers * kHeads * kHead * kHead * kF;
        struct Part { size_t gpu; float * cpu; size_t layers, gpu_row, row; };   // 每行（一格）的浮点数
        const Part parts[5] = {{pre_, m.pre, kLayers, kProjRows, 3 * kDim}, {k_, m.k, kLayers, kDim, kDim}, {r_, m.r, kLayers, kDim, kDim},
                               {decay_, m.decay, kLayers, kHeads, kHeads}, {hidden_, m.hidden, 1, kDim, kDim}};
        size_t bytes = sum;
        for (const Part & p : parts) bytes += p.layers * (size_t)slots * p.row * kF;
        GpuBuffer staging;
        if (!staging.allocate(d_, bytes, {kCached, kHost})) return false;
        std::vector<VkBufferCopy> copies;
        const auto each = [&](auto fn) {      // fn(暂存区偏移, 显存偏移, CPU 地址, 字节数)
            size_t at = sum;
            fn((size_t)0, sum_, m.sum, sum);
            for (const Part & p : parts)
                for (size_t l = 0; l < p.layers; l++)
                    for (int s = 0; s < slots; s++, at += p.row * kF)
                        fn(at, p.gpu + (l * kGpuSlots + (size_t)ring(s)) * p.gpu_row * kF, p.cpu + (l * kPersist + (size_t)s) * p.row, p.row * kF);
        };
        each([&](size_t at, size_t gpu, float * cpu, size_t n) {
            if (to_gpu) std::memcpy(staging.at<char>(at), cpu, n);
            copies.push_back(to_gpu ? VkBufferCopy{at, gpu, n} : VkBufferCopy{gpu, at, n});
        });
        if (!run_once(*d_, [&](VkCommandBuffer cb) {
                d_->vkCmdCopyBuffer(cb, to_gpu ? staging.buf : mem_.buf, to_gpu ? mem_.buf : staging.buf, (uint32_t)copies.size(), copies.data());
            })) return false;
        if (!to_gpu) each([&](size_t at, size_t, float * cpu, size_t n) { std::memcpy(cpu, staging.at<char>(at), n); });
        return true;
    }

    struct LayerMatrices { GpuMatrix proj, o, gate_up, down; };
    std::shared_ptr<VulkanDevice> d_;            // 先于下面的缓冲声明：设备要最后释放
    GpuBuffer weights_, in_, mem_, out_;
    GpuMatrix head_;
    LayerMatrices m_[kLayers];
    Addr zeros_ = 0;
    size_t args_ = 0, pre_ = 0, k_ = 0, r_ = 0, decay_ = 0, hidden_ = 0, sum_ = 0;
    VkPipeline norm_ = VK_NULL_HANDLE, embed_ = VK_NULL_HANDLE, pick_ = VK_NULL_HANDLE, conv_ = VK_NULL_HANDLE,
               attend_ = VK_NULL_HANDLE, gate_ = VK_NULL_HANDLE, store_ = VK_NULL_HANDLE, fold_ = VK_NULL_HANDLE;
    VulkanDevice::Queue * queue_ = nullptr;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cb_ = VK_NULL_HANDLE, layers_cb_ = VK_NULL_HANDLE, head_cb_ = VK_NULL_HANDLE, fold_cb_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    bool pending_ = false;                       // 超时后显卡上可能还在跑，不能再提交
    int base_ = 0;                               // 记忆的第 0 格在环里的位置
    std::vector<Step> steps_;
};

}  // namespace

std::unique_ptr<RefinerGpu> new_refiner_gpu(const RefinerWeights & w, int lanes, int index, std::string * err) {
    auto g = std::make_unique<Gpu>();
    if (!g->init(w, lanes, index, err)) return nullptr;
    return g;
}

}  // namespace suzu::refiner_detail
