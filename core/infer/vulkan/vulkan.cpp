#include "infer/vulkan/vulkan.h"

#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif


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
constexpr int kLanes = 64;              // 一个工作组算 64 个输出
constexpr int kMaxPath = 1024;          // 与 attend.comp 一致

// vkDestroyInstance 排第一：后面的函数取不到时，要靠它释放实例
#define SUZU_VK_FUNCTIONS(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkCreateDevice) X(vkDestroyDevice) \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkGetBufferDeviceAddress) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) \
    X(vkCreateComputePipelines) X(vkDestroyPipeline) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdBindPipeline) X(vkCmdPushConstants) \
    X(vkCmdDispatchIndirect) X(vkCmdPipelineBarrier) X(vkCmdCopyBuffer) X(vkQueueSubmit) X(vkCreateFence) \
    X(vkDestroyFence) X(vkResetFences) X(vkWaitForFences) X(vkGetFenceStatus)

// 权重按 64 个输出一组交错
struct GpuMatrix { VkDeviceAddress w = 0, scale = 0; int groups = 0, blocks = 0; };

}  // namespace

class VulkanDevice {
public:
    static std::shared_ptr<VulkanDevice> get(int index, std::string * err) {
        static std::mutex mu;
        static std::map<int, std::weak_ptr<VulkanDevice>> devices;
        std::lock_guard<std::mutex> lk(mu);
        auto d = devices[index].lock();
        if (d) return d;
        d.reset(new VulkanDevice());
        if (!d->init(index, err)) return nullptr;
        devices[index] = d;
        return d;
    }
    static bool available() { return VulkanDevice().find(-1, nullptr); }
    ~VulkanDevice() {
        if (dev) {
            for (auto p : {qkv, add, up, head, attend, attend_diff, norm, embed}) if (p) vkDestroyPipeline(dev, p, nullptr);
            if (layout) vkDestroyPipelineLayout(dev, layout, nullptr);
            vkDestroyDevice(dev, nullptr);
        }
        if (instance && vkDestroyInstance) vkDestroyInstance(instance, nullptr);
    }

#define X(f) PFN_##f f = nullptr;
    SUZU_VK_FUNCTIONS(X)
#undef X
    VkDevice dev = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline qkv = VK_NULL_HANDLE, add = VK_NULL_HANDLE, up = VK_NULL_HANDLE, head = VK_NULL_HANDLE, attend = VK_NULL_HANDLE,
               attend_diff = VK_NULL_HANDLE, norm = VK_NULL_HANDLE, embed = VK_NULL_HANDLE;
    uint32_t family = 0;
    std::string name;
    bool discrete = false;

    // 每个会话尽量用自己的队列；队列不够时共用，提交要加锁
    struct Queue { VkQueue q = VK_NULL_HANDLE; std::mutex mu; };
    Queue & next_queue() {
        std::lock_guard<std::mutex> lk(mu_);
        return *queues_[next_++ % queues_.size()];
    }

    int memory_type(uint32_t bits, VkMemoryPropertyFlags want) const {
        for (uint32_t i = 0; i < memory_.memoryTypeCount; i++)
            if ((bits >> i & 1) && (memory_.memoryTypes[i].propertyFlags & want) == want) return (int)i;
        return -1;
    }

private:
    VulkanDevice() = default;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_{};
    std::vector<std::unique_ptr<Queue>> queues_;
    size_t next_ = 0;
    std::mutex mu_;

    static PFN_vkGetInstanceProcAddr loader() {
#if defined(_WIN32)
        static HMODULE lib = LoadLibraryExA("vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return lib ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(lib, "vkGetInstanceProcAddr")) : nullptr;
#else
        static void * lib = dlopen("libvulkan.so.1", RTLD_NOW);
        if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW);
        return lib ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr")) : nullptr;
#endif
    }

    bool usable(VkPhysicalDevice p) const {
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
        vkGetPhysicalDeviceFeatures2(p, &f2);
        return f12.bufferDeviceAddress && f12.scalarBlockLayout && f13.shaderIntegerDotProduct;
    }

    // 选好显卡，不建设备
    bool find(int index, std::string * err) {
        auto fail = [&](const char * why) { if (err) *err = std::string("vulkan: ") + why; return false; };
        const auto gipa = loader();
        if (!gipa) return fail("no loader");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ic.pApplicationInfo = &app;
        const auto create = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
        if (!create || create(&ic, nullptr, &instance) != VK_SUCCESS) return fail("cannot create instance");
#define X(f) f = reinterpret_cast<PFN_##f>(gipa(instance, #f)); if (!f) return fail("missing " #f);
        SUZU_VK_FUNCTIONS(X)
#undef X
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> all(count);
        vkEnumeratePhysicalDevices(instance, &count, all.data());
        const bool automatic = index < 0;
        for (VkPhysicalDevice p : all) {
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(p, &props);
            const bool discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if ((!discrete && props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) || props.apiVersion < VK_API_VERSION_1_3) continue;
            if (!usable(p)) continue;
            const bool take = automatic ? !phys_ || discrete : index-- == 0;
            if (take) { phys_ = p; name = props.deviceName; this->discrete = discrete; }
            if (take && (discrete || !automatic)) break;
        }
        return phys_ || fail("no usable device");
    }

    bool init(int index, std::string * err) {
        auto fail = [&](const char * why) { if (err) *err = std::string("vulkan: ") + why; return false; };
        if (!find(index, err)) return false;
        VkPhysicalDeviceVulkan13Features use13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        use13.shaderIntegerDotProduct = VK_TRUE;
        VkPhysicalDeviceVulkan12Features use12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &use13};
        use12.bufferDeviceAddress = use12.scalarBlockLayout = VK_TRUE;

        vkGetPhysicalDeviceMemoryProperties(phys_, &memory_);
        uint32_t nf = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(phys_, &nf, nullptr);
        std::vector<VkQueueFamilyProperties> fam(nf);
        vkGetPhysicalDeviceQueueFamilyProperties(phys_, &nf, fam.data());
        // 优先用只做计算的队列：不和界面、游戏的图形提交排队
        int pick = -1;
        for (int i = 0; i < (int)nf; i++) {
            if (!(fam[(size_t)i].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            if (!(fam[(size_t)i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { pick = i; break; }
            if (pick < 0) pick = i;
        }
        if (pick < 0) return fail("no compute queue");
        family = (uint32_t)pick;
        const uint32_t nq = std::min(fam[family].queueCount, 4u);
        const float prio[4] = {1, 1, 1, 1};
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, nq, prio};
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &use12};
        dc.queueCreateInfoCount = 1;
        dc.pQueueCreateInfos = &qc;
        if (vkCreateDevice(phys_, &dc, nullptr, &dev) != VK_SUCCESS) return fail("cannot create device");
        for (uint32_t i = 0; i < nq; i++) {
            queues_.push_back(std::make_unique<Queue>());
            vkGetDeviceQueue(dev, family, i, &queues_.back()->q);
        }

        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 128};
        VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lc.pushConstantRangeCount = 1;
        lc.pPushConstantRanges = &range;
        if (vkCreatePipelineLayout(dev, &lc, nullptr, &layout) != VK_SUCCESS) return fail("cannot create layout");
        auto make = [&](const uint32_t * code, size_t bytes, uint32_t spec, VkPipeline * out) {
            VkShaderModuleCreateInfo mc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code};
            VkShaderModule mod;
            if (vkCreateShaderModule(dev, &mc, nullptr, &mod) != VK_SUCCESS) return false;
            const VkSpecializationMapEntry entry{0, 0, 4};
            const VkSpecializationInfo si{1, &entry, 4, &spec};
            VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            pc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", &si};
            pc.layout = layout;
            const bool ok = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pc, nullptr, out) == VK_SUCCESS;
            vkDestroyShaderModule(dev, mod, nullptr);
            return ok;
        };
        const bool ok = make(kMatmulSpv, sizeof kMatmulSpv, 0, &qkv) && make(kMatmulSpv, sizeof kMatmulSpv, 1, &add) &&
                        make(kMatmulSpv, sizeof kMatmulSpv, 2, &up) && make(kMatmulSpv, sizeof kMatmulSpv, 3, &head) &&
                        make(kAttendSpv, sizeof kAttendSpv, 0, &attend) && make(kAttendSpv, sizeof kAttendSpv, 1, &attend_diff) &&
                        make(kNormSpv, sizeof kNormSpv, 0, &norm) && make(kNormSpv, sizeof kNormSpv, 1, &embed);
        return ok || fail("cannot create pipelines");
    }
};

namespace {

class GpuBuffer {
public:
    GpuBuffer() = default;
    ~GpuBuffer() { release(); }
    GpuBuffer(const GpuBuffer &) = delete;
    GpuBuffer & operator=(const GpuBuffer &) = delete;
    // 依次尝试各种内存属性，取第一种分配得到的
    bool allocate(std::shared_ptr<VulkanDevice> d, size_t bytes, std::initializer_list<VkMemoryPropertyFlags> kinds) {
        d_ = std::move(d);
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size = bytes;
        bc.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                   VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
        if (d_->vkCreateBuffer(d_->dev, &bc, nullptr, &buf) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        d_->vkGetBufferMemoryRequirements(d_->dev, buf, &req);
        VkMemoryAllocateFlagsInfo fi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        for (VkMemoryPropertyFlags kind : kinds) {
            const int type = d_->memory_type(req.memoryTypeBits, kind);
            if (type < 0) continue;
            const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, req.size, (uint32_t)type};
            if (d_->vkAllocateMemory(d_->dev, &ai, nullptr, &mem_) != VK_SUCCESS) { mem_ = VK_NULL_HANDLE; continue; }
            if (d_->vkBindBufferMemory(d_->dev, buf, mem_, 0) != VK_SUCCESS) return false;
            if ((kind & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                d_->vkMapMemory(d_->dev, mem_, 0, VK_WHOLE_SIZE, 0, &host) != VK_SUCCESS) return false;
            const VkBufferDeviceAddressInfo di{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buf};
            addr = d_->vkGetBufferDeviceAddress(d_->dev, &di);
            return true;
        }
        return false;
    }
    void release() {
        if (!d_) return;
        if (buf) d_->vkDestroyBuffer(d_->dev, buf, nullptr);
        if (mem_) d_->vkFreeMemory(d_->dev, mem_, nullptr);
        buf = VK_NULL_HANDLE;
        mem_ = VK_NULL_HANDLE;
        d_.reset();
    }
    template<class T> T * at(size_t bytes) const { return reinterpret_cast<T *>(static_cast<char *>(host) + bytes); }

    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceAddress addr = 0;
    void * host = nullptr;

private:
    std::shared_ptr<VulkanDevice> d_;
    VkDeviceMemory mem_ = VK_NULL_HANDLE;
};

constexpr VkMemoryPropertyFlags kLocal = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags kHost = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags kCached = kHost | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

float half_to_float(half h) {
    const uint32_t sign = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023;
    float r;
    if (e == 0) { r = (float)m * 0x1p-24f; return sign ? -r : r; }
    const uint32_t bits = sign | (e == 31 ? 0x7f800000u : (e + 112) << 23) | (m << 13);
    std::memcpy(&r, &bits, 4);
    return r;
}

// 一次性命令：录制、提交、等完
bool run_once(VulkanDevice & d, const std::function<void(VkCommandBuffer)> & record) {
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, d.family};
    VkCommandPool pool;
    if (d.vkCreateCommandPool(d.dev, &pc, nullptr, &pool) != VK_SUCCESS) return false;
    const VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cb;
    VkFence fence = VK_NULL_HANDLE;
    const VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    bool ok = d.vkAllocateCommandBuffers(d.dev, &ca, &cb) == VK_SUCCESS && d.vkCreateFence(d.dev, &fc, nullptr, &fence) == VK_SUCCESS;
    if (ok) {
        const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        d.vkBeginCommandBuffer(cb, &bi);
        // 前后都与别的提交、与 CPU 隔开
        const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                                 VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
        const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        d.vkCmdPipelineBarrier(cb, all, all, 0, 1, &mb, 0, nullptr, 0, nullptr);
        record(cb);
        d.vkCmdPipelineBarrier(cb, all, all | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        auto & q = d.next_queue();
        std::lock_guard<std::mutex> lk(q.mu);
        ok = d.vkEndCommandBuffer(cb) == VK_SUCCESS && d.vkQueueSubmit(q.q, 1, &si, fence) == VK_SUCCESS &&
             d.vkWaitForFences(d.dev, 1, &fence, VK_TRUE, 10'000'000'000ull) == VK_SUCCESS;
    }
    if (fence) d.vkDestroyFence(d.dev, fence, nullptr);
    d.vkDestroyCommandPool(d.dev, pool, nullptr);
    return ok;
}

}  // namespace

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
struct MatmulPush {
    VkDeviceAddress w, scale, bias, q, d, src, dst, dst_q, dst_d, map;
    uint32_t blocks, stride, q_groups, cells, mapped;
};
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

    // 先轮询再睡眠：睡眠醒来比一次解码还慢。提交后不能中途取消，只能等它做完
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

    VkResult wait(std::atomic<uint64_t> * beats) {
        auto & d = *w_->d;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0;; i++) {
            const VkResult r = d.vkGetFenceStatus(d.dev, fence_);
            if (r != VK_NOT_READY) return r;
            if (beats && !(i & 15)) beats->fetch_add(1, std::memory_order_relaxed);
            if ((i & 15) == 15 && std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(3)) break;
            for (int k = 0; k < 16; k++) {
#if defined(__x86_64__) || defined(_M_X64)
                _mm_pause();
#endif
            }
        }
        const VkResult r = d.vkWaitForFences(d.dev, 1, &fence_, VK_TRUE, 500'000'000ull);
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

void release_in_background(std::unique_ptr<VulkanDecoder> decoder, std::shared_ptr<const void> source) {
    if (!decoder) return;
#ifdef _WIN32
    struct Job {
        std::shared_ptr<const void> source;           // 后声明的先析构
        std::unique_ptr<VulkanDecoder> decoder;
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
