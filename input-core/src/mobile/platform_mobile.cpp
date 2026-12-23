#include "hollow/platform.h"

namespace suzu::input::hollow {

// 设置迁移、语法模型的开关和主词库包都由 App 在启动前处理；推理在另一个进程，自己会发现词库变了
void platform_start(const std::string &) {}
void platform_prepare(const std::string &, const std::string &) {}
void platform_lexicon_changed() {}
void platform_index_ready(const std::string &, const std::vector<std::string> &) {}
void platform_slow_swap(int, int) {}

}  // namespace suzu::input::hollow
