#include "model/gpu_backend.h"

#include <mutex>

#include "ggml-backend.h"

#if defined(SUZU_HAS_VULKAN)
#include "ggml-vulkan.h"
#endif

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace suzu {

namespace {

#if defined(SUZU_HAS_VULKAN)
// 显存太小的独显（旧卡）放不下两个模型和 KV，按 1 GB 为下限
constexpr size_t kMinDeviceMemory = size_t{1} << 30;

// vulkan-1.dll 是延迟加载的：先确认系统里有它，否则第一次调用 Vulkan 函数时进程直接崩溃
bool vulkan_loader_present() {
#if defined(_WIN32)
    HMODULE h = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!h) return false;
    FreeLibrary(h);   // 延迟加载会再引用一次，这里只是探测
    return true;
#else
    return true;
#endif
}

#if defined(_MSC_VER)
// 延迟加载失败或 Vulkan 初始化时驱动出错，都只算“不支持”，不让输入法进程崩溃
ggml_backend_reg_t vk_reg_guarded() {
    __try {
        return ggml_backend_vk_reg();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
#else
ggml_backend_reg_t vk_reg_guarded() { return ggml_backend_vk_reg(); }
#endif
#endif

GpuProbe run_probe() {
    GpuProbe p;
#if !defined(SUZU_HAS_VULKAN)
    p.reason = "no_backend";
    return p;
#else
    p.compiled = true;
    if (!vulkan_loader_present()) { p.reason = "no_loader"; return p; }
    ggml_backend_reg_t reg = vk_reg_guarded();
    if (!reg) { p.reason = "init_failed"; return p; }
    {
        std::lock_guard<std::mutex> lk(ggml_registry_mutex());
        ggml_backend_register(reg);
    }
    bool saw_discrete = false;
    for (size_t i = 0; i < ggml_backend_reg_dev_count(reg); i++) {
        ggml_backend_dev_t d = ggml_backend_reg_dev_get(reg, i);
        if (ggml_backend_dev_type(d) != GGML_BACKEND_DEVICE_TYPE_GPU) continue;   // 跳过集成显卡（IGPU）
        saw_discrete = true;
        size_t free_mem = 0, total_mem = 0;
        ggml_backend_dev_memory(d, &free_mem, &total_mem);
        if (total_mem < kMinDeviceMemory) continue;
        p.supported = true;
        p.dev = d;
        p.device = ggml_backend_dev_description(d);
        return p;
    }
    p.reason = saw_discrete ? "low_memory" : "no_discrete_gpu";
    return p;
#endif
}

}  // namespace

bool gpu_backend_compiled() {
#if defined(SUZU_HAS_VULKAN)
    return true;
#else
    return false;
#endif
}

std::mutex & ggml_registry_mutex() {
    static std::mutex mu;
    return mu;
}

const GpuProbe & gpu_probe() {
    static std::once_flag once;
    static GpuProbe result;
    std::call_once(once, [] { result = run_probe(); });
    return result;
}

}  // namespace suzu
