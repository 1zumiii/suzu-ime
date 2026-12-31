#include "infer/vulkan/vulkan.h"
#include "infer/vulkan/vulkan_device.h"

namespace suzu::nn {
namespace {

const uint32_t kMatmulSpv[] =
#include "matmul.spv.inc"
    ;
const uint32_t kAttendSpv[] =
#include "attend.spv.inc"
    ;
const uint32_t kNormSpv[] =
#include "norm.spv.inc"
    ;

constexpr int kWidth = 768, kFfn = 3072, kHeads = 12;
constexpr int kMaxPath = 1024;          // 与 attend.comp 一致

}  // namespace

bool VulkanDevice::make_pipelines() {
    return make_pipeline(kMatmulSpv, sizeof kMatmulSpv, 0, &qkv) && make_pipeline(kMatmulSpv, sizeof kMatmulSpv, 1, &add) &&
           make_pipeline(kMatmulSpv, sizeof kMatmulSpv, 2, &up) && make_pipeline(kMatmulSpv, sizeof kMatmulSpv, 3, &head) &&
           make_pipeline(kAttendSpv, sizeof kAttendSpv, 0, &attend) && make_pipeline(kAttendSpv, sizeof kAttendSpv, 1, &attend_diff) &&
           make_pipeline(kNormSpv, sizeof kNormSpv, 0, &norm) && make_pipeline(kNormSpv, sizeof kNormSpv, 1, &embed);
}

// 显存里的一份权重，同一份模型的各会话共用
class VulkanWeights {
public:
    struct Layer {
        VkDeviceAddress norm1_w, norm1_b, norm2_w, norm2_b, qkv_b, out_b, up_b, down_b;
        GpuMatrix qkv, out, up, down;
    };
    std::shared_ptr<VulkanDevice> d;
    VkDeviceAddress pos = 0, norm_w = 0, norm_b = 0;
    GpuMatrix head;
    std::vector<Layer> layers;

    static std::shared_ptr<VulkanWeights> get(const VulkanModel & m, int device, std::string * err) {
        static std::mutex mu;
        static std::map<std::pair<const void *, int>, std::weak_ptr<VulkanWeights>> all;
        std::lock_guard<std::mutex> lk(mu);
        auto & slot = all[{m.source, device}];
        if (auto w = slot.lock()) return w;
        auto w = std::make_shared<VulkanWeights>();
        w->d = VulkanDevice::get(device, err);
        if (!w->d) return nullptr;
        if (!w->upload(m)) { if (err) *err = "vulkan: cannot upload weights"; return nullptr; }
        slot = w;
        return w;
    }

private:
    GpuBuffer buf_;

    bool upload(const VulkanModel & m) {
        // 第一遍只算大小，第二遍写进暂存区
        GpuBuffer staging;
        size_t at = 0;
        bool write = false;
        auto floats = [&](const float * p, size_t n, size_t padded) {
            const size_t off = at;
            if (write) {
                std::memcpy(staging.at<float>(off), p, n * 4);
                std::memset(staging.at<float>(off) + n, 0, (padded - n) * 4);
            }
            at += (padded * 4 + 63) & ~(size_t)63;
            return buf_.addr + off;
        };
        auto matrix = [&](const Q8Block * src, int rows, int cols) {
            GpuMatrix g;
            g.blocks = cols / kBlock;
            g.groups = (rows + kLanes - 1) / kLanes;
            const size_t n = (size_t)g.groups * g.blocks;
            g.w = buf_.addr + at;
            g.scale = g.w + n * 8 * kLanes * 4;
            if (write) {
                auto * w = staging.at<uint32_t>(at);
                auto * s = reinterpret_cast<float *>(w + n * 8 * kLanes);
                for (int gi = 0; gi < g.groups; gi++)
                    for (int b = 0; b < g.blocks; b++, w += 8 * kLanes, s += kLanes)
                        for (int lane = 0; lane < kLanes; lane++) {
                            const int row = gi * kLanes + lane;
                            uint32_t q[8] = {};
                            float scale = 0;
                            if (row < rows) {
                                const Q8Block & blk = src[(size_t)row * g.blocks + b];
                                std::memcpy(q, blk.q, 32);
                                scale = half_to_float(blk.d);
                            }
                            for (int k = 0; k < 8; k++) w[k * kLanes + lane] = q[k];
                            s[lane] = scale;
                        }
            }
            at += n * 9 * kLanes * 4;
            return g;
        };
        auto lay = [&] {
            at = 0;
            layers.clear();
            const auto & s = *m.source;
            for (const LayerSource * l : m.layers) {
                Layer g;
                g.norm1_w = floats(l->norm1_w, kWidth, kWidth);
                g.norm1_b = floats(l->norm1_b, kWidth, kWidth);
                g.norm2_w = floats(l->norm2_w, kWidth, kWidth);
                g.norm2_b = floats(l->norm2_b, kWidth, kWidth);
                g.qkv_b = floats(l->qkv_b, (size_t)s.qkv_rows, ((size_t)s.qkv_rows + 63) & ~(size_t)63);
                g.out_b = floats(l->out_b, kWidth, kWidth);
                g.up_b = floats(l->up_b, kFfn, kFfn);
                g.down_b = floats(l->down_b, kWidth, kWidth);
                g.qkv = matrix(l->qkv_w, s.qkv_rows, kWidth);
                g.out = matrix(l->out_w, kWidth, kWidth);
                g.up = matrix(l->up_w, kFfn, kWidth);
                g.down = matrix(l->down_w, kWidth, kFfn);
                layers.push_back(g);
            }
            pos = floats(s.pos, (size_t)m.meta->n_ctx_train * kWidth, (size_t)m.meta->n_ctx_train * kWidth);
            norm_w = floats(s.norm_w, kWidth, kWidth);
            norm_b = floats(s.norm_b, kWidth, kWidth);
            head = matrix(s.tok, m.meta->n_vocab, kWidth);
        };
        lay();
        const size_t bytes = at;
        if (!buf_.allocate(d, bytes, {kLocal}) || !staging.allocate(d, bytes, {kCached, kHost})) return false;
        write = true;
        lay();
        return run_once(*d, [&](VkCommandBuffer cb) {
            const VkBufferCopy c{0, 0, bytes};
            d->vkCmdCopyBuffer(cb, staging.buf, buf_.buf, 1, &c);
        });
    }
};

namespace {

// 与 *.comp 里的 Push 逐字段对应（scalar 布局）
struct AttendPush {
    VkDeviceAddress qkv, kv, path, begin, map, dst_q, dst_d;
    uint32_t stride, cells, lam, mapped;
};
struct NormPush {
    VkDeviceAddress x, w, b, dst_q, dst_d, tok, tok_scale, pos, items;
    uint32_t rows_max;
    float eps;
};
static_assert(sizeof(MatmulPush) <= 128 && sizeof(AttendPush) <= 128 && sizeof(NormPush) <= 128);

class Decoder final : public VulkanDecoder {
public:
    Decoder(const VulkanModel & m, int cells, int max_batch) : m_(m), n_cells_(cells), max_batch_(max_batch) {}
    ~Decoder() override {
        if (!w_) return;
        auto & d = *w_->d;
        if (pending_) d.vkWaitForFences(d.dev, 1, &fence_, VK_TRUE, ~0ull);
        if (fence_) d.vkDestroyFence(d.dev, fence_, nullptr);
        if (pool_) d.vkDestroyCommandPool(d.dev, pool_, nullptr);
    }

    bool init(int device, std::string * err) {
        auto fail = [&](const char * why) { if (err && err->empty()) *err = why; return false; };
        w_ = VulkanWeights::get(m_, device, err);
        if (!w_) return fail("vulkan: no weights");
        const auto & d = w_->d;
        queue_ = &d->next_queue();
        const auto & s = *m_.source;
        const size_t n = (size_t)max_batch_;
        stride_ = (s.qkv_rows + 63) / 64 * 64;
        vocab_ = w_->head.groups * kLanes;

        // 主机写、GPU 读的输入：字、位置、格子、路径、输出行、派发参数
        size_t at = 0;
        auto part = [&](size_t count) { const size_t o = at; at += (count * 4 + 63) & ~(size_t)63; return o; };
        items_ = part(2 * n);
        cell_ = part(n);
        begin_ = part(n + 1);
        outs_ = part(n);
        path_max_ = n * (size_t)std::min(kMaxPath, m_.meta->n_ctx_train);
        args_ = part((m_.layers.size() * 7 + 2) * 3);
        path_ = part(path_max_);
        if (!in_.allocate(d, at, {kLocal | kHost, kHost})) return fail("cannot create context");

        // 只在 GPU 上用的中间结果
        size_t gpu = 0;
        auto local = [&](size_t bytes) { const size_t o = gpu; gpu += (bytes + 63) & ~(size_t)63; return o; };
        const size_t x = local(n * kWidth * 4), xo = local(n * kWidth * 4), qkv = local(n * stride_ * 4);
        const size_t q = local(n * kWidth), sc = local(n * kWidth / kBlock * 4);
        const size_t fq = local(n * kFfn), fd = local(n * kFfn / kBlock * 4);
        kv_layer_ = (size_t)n_cells_ * kWidth * 2 * sizeof(half);
        const size_t kv = kv_at_ = local(kv_layer_ * m_.layers.size());
        if (!gpu_.allocate(d, gpu, {kLocal}) || !out_.allocate(d, n * vocab_ * 4, {kCached, kHost})) return fail("cannot create context");

        const VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, d->family};
        if (d->vkCreateCommandPool(d->dev, &pc, nullptr, &pool_) != VK_SUCCESS) return fail("cannot create context");
        const VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        const VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (d->vkAllocateCommandBuffers(d->dev, &ca, &cb_) != VK_SUCCESS ||
            d->vkCreateFence(d->dev, &fc, nullptr, &fence_) != VK_SUCCESS) return fail("cannot create context");

        const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        d->vkBeginCommandBuffer(cb_, &bi);
        const auto g = gpu_.addr, in = in_.addr;
        auto matmul = [&](VkPipeline p, const GpuMatrix & a, MatmulPush push, bool out) {
            push.w = a.w;
            push.scale = a.scale;
            push.blocks = (uint32_t)a.blocks;
            dispatch(p, push, a.groups, out);
        };
        NormPush np{g + x, w_->layers[0].norm1_w, w_->layers[0].norm1_b, g + q, g + sc, w_->head.w, w_->head.scale, w_->pos,
                    in + items_, (uint32_t)n, s.eps};
        dispatch(d->embed, np, 0, false);
        const uint32_t cells = (uint32_t)n_cells_;
        for (size_t i = 0; i < w_->layers.size(); i++) {
            const auto & l = w_->layers[i];
            const bool last = i + 1 == w_->layers.size();
            const auto res = g + (last ? xo : x);       // 最后一层注意力之后只剩要输出的行
            const auto layer_kv = g + kv + kv_layer_ * i;
            MatmulPush p{};
            p.bias = l.qkv_b; p.q = g + q; p.d = g + sc; p.dst = g + qkv; p.dst_q = layer_kv; p.map = in + cell_;
            p.stride = (uint32_t)stride_; p.q_groups = (uint32_t)s.q_dim / kLanes; p.cells = cells;
            matmul(d->qkv, l.qkv, p, false);
            const AttendPush ap{g + qkv, layer_kv, in + path_, in + begin_, in + outs_, g + q, g + sc,
                                (uint32_t)stride_, cells, (uint32_t)s.q_dim + 2 * kWidth, last};
            dispatch(s.diff ? d->attend_diff : d->attend, ap, kHeads, last);
            p = {};
            p.bias = l.out_b; p.q = g + q; p.d = g + sc; p.src = g + x; p.dst = res; p.map = in + outs_;
            p.stride = kWidth; p.mapped = last;
            matmul(d->add, l.out, p, last);
            np = {res, l.norm2_w, l.norm2_b, g + q, g + sc, 0, 0, 0, 0, 0, s.eps};
            dispatch(d->norm, np, 0, last);
            p = {};
            p.bias = l.up_b; p.q = g + q; p.d = g + sc; p.dst_q = g + fq; p.dst_d = g + fd; p.stride = kFfn;
            matmul(d->up, l.up, p, last);
            p = {};
            p.bias = l.down_b; p.q = g + fq; p.d = g + fd; p.src = p.dst = res; p.stride = kWidth;
            matmul(d->add, l.down, p, last);
            np.w = last ? w_->norm_w : w_->layers[i + 1].norm1_w;
            np.b = last ? w_->norm_b : w_->layers[i + 1].norm1_b;
            dispatch(d->norm, np, 0, last);
        }
        MatmulPush p{};
        p.q = g + q; p.d = g + sc; p.dst = out_.addr; p.stride = (uint32_t)vocab_;
        matmul(d->head, w_->head, p, true);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        d->vkCmdPipelineBarrier(cb_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        return d->vkEndCommandBuffer(cb_) == VK_SUCCESS || fail("cannot create context");
    }

    bool compute(const infer::Batch & batch, const Placement & place, std::atomic<uint64_t> * beats) override {
        if (!place.size() || place.size() > max_batch_ || pending_ || place.path.size() > path_max_) return false;
        const size_t n = place.rows.size(), out = place.out_rows.size();
        auto * items = in_.at<uint32_t>(items_);
        for (size_t i = 0; i < n; i++) {
            const auto & it = batch.items[(size_t)place.rows[i]];
            items[i] = (uint32_t)it.token;
            items[(size_t)max_batch_ + i] = (uint32_t)it.pos;
        }
        std::memcpy(in_.at<int32_t>(cell_), place.cell.data(), n * 4);
        std::memcpy(in_.at<int32_t>(begin_), place.path_begin.data(), (n + 1) * 4);
        std::memcpy(in_.at<int32_t>(path_), place.path.data(), place.path.size() * 4);
        std::memcpy(in_.at<int32_t>(outs_), place.out_rows.data(), out * 4);
        auto * args = in_.at<VkDispatchIndirectCommand>(args_);
        for (size_t i = 0; i < steps_.size(); i++) {
            const uint32_t rows = (uint32_t)(steps_[i].out ? out : n);
            args[i] = steps_[i].groups ? VkDispatchIndirectCommand{(uint32_t)steps_[i].groups, rows, 1} : VkDispatchIndirectCommand{rows, 1, 1};
        }
        auto & d = *w_->d;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb_;
        d.vkResetFences(d.dev, 1, &fence_);
        VkResult r;
        {
            std::lock_guard<std::mutex> lk(queue_->mu);
            r = d.vkQueueSubmit(queue_->q, 1, &si, fence_);
        }
        return r == VK_SUCCESS && wait(beats) == VK_SUCCESS;
    }

    const std::string & device() const override { return w_->d->name; }
    bool discrete() const override { return w_->d->discrete; }
    const float * logits() const override { return out_.at<float>(0); }
    int stride() const override { return vocab_; }

    bool load_kv(const half * kv, int cells) override { return copy_kv(const_cast<half *>(kv), cells, true); }
    bool save_kv(half * kv, int cells) override { return copy_kv(kv, cells, false); }

private:
    struct Step { int groups; bool out; };       // groups 为 0：一个工作组一行

    template<class P> void dispatch(VkPipeline p, const P & push, int groups, bool out) {
        auto & d = *w_->d;
        d.vkCmdBindPipeline(cb_, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        d.vkCmdPushConstants(cb_, d.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
        d.vkCmdDispatchIndirect(cb_, in_.buf, args_ + steps_.size() * sizeof(VkDispatchIndirectCommand));
        steps_.push_back({groups, out});
        const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
        d.vkCmdPipelineBarrier(cb_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }

    bool copy_kv(half * kv, int cells, bool to_gpu) {
        if (cells <= 0) return true;
        const size_t part = (size_t)n_cells_ * kHeadDim * sizeof(half), used = (size_t)cells * kHeadDim * sizeof(half);
        const size_t parts = m_.layers.size() * 2 * kHeads;
        GpuBuffer staging;
        if (!staging.allocate(w_->d, parts * used, {kCached, kHost})) return false;
        std::vector<VkBufferCopy> copies;
        for (size_t i = 0; i < parts; i++) {
            if (to_gpu) std::memcpy(staging.at<char>(i * used), reinterpret_cast<const char *>(kv) + i * part, used);
            const VkDeviceSize s = i * used, g = kv_at_ + i * part;
            copies.push_back(to_gpu ? VkBufferCopy{s, g, used} : VkBufferCopy{g, s, used});
        }
        if (!run_once(*w_->d, [&](VkCommandBuffer cb) {
                w_->d->vkCmdCopyBuffer(cb, to_gpu ? staging.buf : gpu_.buf, to_gpu ? gpu_.buf : staging.buf,
                                       (uint32_t)copies.size(), copies.data());
            })) return false;
        if (!to_gpu) for (size_t i = 0; i < parts; i++) std::memcpy(reinterpret_cast<char *>(kv) + i * part, staging.at<char>(i * used), used);
        return true;
    }

    // 提交后不能中途取消，只能等它做完
    VkResult wait(std::atomic<uint64_t> * beats) {
        const VkResult r = wait_fence(*w_->d, fence_, beats);
        pending_ = r == VK_TIMEOUT;
        return r;
    }

    const VulkanModel m_;
    const int n_cells_, max_batch_;
    std::shared_ptr<VulkanWeights> w_;           // 先于下面的缓冲声明：设备要最后释放
    GpuBuffer in_, gpu_, out_;
    size_t items_ = 0, cell_ = 0, begin_ = 0, outs_ = 0, args_ = 0, path_ = 0, path_max_ = 0, kv_layer_ = 0, kv_at_ = 0;
    int stride_ = 0, vocab_ = 0;
    VulkanDevice::Queue * queue_ = nullptr;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cb_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    bool pending_ = false;                       // 超时后 GPU 上可能还在跑，不能再提交
    std::vector<Step> steps_;
};

}  // namespace

void release_in_background(std::shared_ptr<void> decoder, std::shared_ptr<const void> source) {
    if (!decoder) return;
#ifdef _WIN32
    struct Job {
        std::shared_ptr<const void> source;           // 后声明的先析构
        std::shared_ptr<void> decoder;
        HMODULE self = nullptr;                       // 释放完之前本模块不能被卸载
    };
    auto job = std::make_unique<Job>();
    job->source = std::move(source);
    job->decoder = std::move(decoder);
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&release_in_background), &job->self)) return;
    const auto run = [](PTP_CALLBACK_INSTANCE inst, void * p) {
        std::unique_ptr<Job> j(static_cast<Job *>(p));
        FreeLibraryWhenCallbackReturns(inst, j->self);
        CallbackMayRunLong(inst);
    };
    if (TrySubmitThreadpoolCallback(run, job.get(), nullptr)) job.release();
    else FreeLibrary(job->self);                      // 排不进线程池：就地释放
#else
    decoder.reset();
#endif
}

bool vulkan_available() { return VulkanDevice::available(); }

std::unique_ptr<VulkanDecoder> new_vulkan_decoder(const VulkanModel & model, int cells, int max_batch, int index, std::string * err) {
    auto s = std::make_unique<Decoder>(model, cells, max_batch);
    if (!s->init(index, err)) return nullptr;
    return s;
}

}  // namespace suzu::nn
