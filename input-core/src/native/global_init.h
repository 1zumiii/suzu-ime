// 业务层在进程内的一次性初始化，新旧引擎共用。
#pragma once
#include <string>

namespace suzu::input::native {

// 进程内初始化一次（推理后端、日志目录）。user_dir 为用户目录，shared_dir 为随包的共享目录
void native_global_init(const std::string & user_dir, const std::string & shared_dir);

// 宿主快照来自任意线程。公式上文由上屏钩子和下一键负责预热，避免原文冲掉语义缓存。
bool can_prepare_raw_context();

}  // namespace suzu::input::native
