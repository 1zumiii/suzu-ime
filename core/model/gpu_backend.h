#pragma once
// 硬件加速（ime-188）：按需登记 GPU 后端并挑选设备。
//
// 构建时编入 Vulkan（SUZU_VULKAN），但 ggml 不自动登记它，免得只用 CPU 的用户也加载显卡驱动。
// 只有硬件加速打开、或设置页需要知道设备是否支持时才调用这里，第一次调用才初始化 Vulkan。

#include <mutex>
#include <string>

struct ggml_backend_device;

namespace suzu {

struct GpuProbe {
    bool compiled = false;    // 构建里有 GPU 后端（目前只有 Windows 的 Vulkan）
    bool supported = false;   // 有可用的独立显卡
    std::string device;       // 选中的设备名（supported 时）
    std::string reason;       // 不支持的原因，写日志与状态用：no_backend、no_loader、init_failed、no_discrete_gpu、low_memory
    ggml_backend_device * dev = nullptr;   // 选中的设备（supported 时）
};

// 编入了 GPU 后端时为 true；不触发任何初始化
bool gpu_backend_compiled();

// 检测并缓存结果（只在第一次调用时初始化 Vulkan，线程安全）。
// 只认独立显卡：集成显卡实测比 CPU 慢 2.3～2.6 倍（2 CU RDNA2，ime-183），主流核显未测，先不启用
const GpuProbe & gpu_probe();

// ggml 的后端注册表是没有锁的全局 vector：gpu_probe 第一次调用时往里登记 Vulkan，
// 模型加载、建上下文时 llama.cpp 会遍历它。两者都要持有这把锁，免得设置页检测设备时恰逢模型加载。
// 持锁期间不要调用 gpu_probe（它自己会拿这把锁）
std::mutex & ggml_registry_mutex();

}  // namespace suzu
