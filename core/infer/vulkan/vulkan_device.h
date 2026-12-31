// Vulkan 后端内部共用：设备与流水线、缓冲、一次性命令、等待。只在 SUZU_VULKAN 构建里包含。
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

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

#include "infer/native/kernels.h"

namespace suzu::nn {

constexpr int kLanes = 64;              // 一个工作组算 64 个输出

// vkDestroyInstance 排第一：后面的函数取不到时，要靠它释放实例
#define SUZU_VK_FUNCTIONS(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkCreateDevice) X(vkDestroyDevice) \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkGetBufferDeviceAddress) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) \
    X(vkCreateComputePipelines) X(vkDestroyPipeline) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdBindPipeline) X(vkCmdPushConstants) \
    X(vkCmdDispatch) X(vkCmdDispatchIndirect) X(vkCmdPipelineBarrier) X(vkCmdCopyBuffer) X(vkQueueSubmit) X(vkCreateFence) \
    X(vkDestroyFence) X(vkResetFences) X(vkWaitForFences) X(vkGetFenceStatus)

// 权重按 64 个输出一组交错
struct GpuMatrix { VkDeviceAddress w = 0, scale = 0; int groups = 0, blocks = 0; };

// matmul.comp 的参数，逐字段对应（scalar 布局）
struct MatmulPush {
    VkDeviceAddress w, scale, bias, q, d, src, dst, dst_q, dst_d, map;
    uint32_t blocks, stride, q_groups, cells, mapped;
};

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

    // 所有流水线共用一个布局：128 字节的 push constant。spec 是着色器里 0 号特化常量
    bool make_pipeline(const uint32_t * code, size_t bytes, uint32_t spec, VkPipeline * out) const {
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
    }

private:
    VulkanDevice() = default;
    bool make_pipelines();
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
        return make_pipelines() || fail("cannot create pipelines");
    }
};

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

inline float half_to_float(half h) {
    const uint32_t sign = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023;
    float r;
    if (e == 0) { r = (float)m * 0x1p-24f; return sign ? -r : r; }
    const uint32_t bits = sign | (e == 31 ? 0x7f800000u : (e + 112) << 23) | (m << 13);
    std::memcpy(&r, &bits, 4);
    return r;
}

// 一次性命令：录制、提交、等完
inline bool run_once(VulkanDevice & d, const std::function<void(VkCommandBuffer)> & record) {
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

// 先轮询再睡眠：睡眠醒来比一次解码还慢。返回 VK_TIMEOUT 时显卡上可能还在跑
inline VkResult wait_fence(VulkanDevice & d, VkFence fence, std::atomic<uint64_t> * beats) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0;; i++) {
        const VkResult r = d.vkGetFenceStatus(d.dev, fence);
        if (r != VK_NOT_READY) return r;
        if (beats && !(i & 15)) beats->fetch_add(1, std::memory_order_relaxed);
        if ((i & 15) == 15 && std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(3)) break;
        for (int k = 0; k < 16; k++) {
#if defined(__x86_64__) || defined(_M_X64)
            _mm_pause();
#endif
        }
    }
    return d.vkWaitForFences(d.dev, 1, &fence, VK_TRUE, 500'000'000ull);
}

}  // namespace suzu::nn
