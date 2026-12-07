// 原生流水线用的推理后端：桌面端是进程内引擎（ai_link_inproc.cpp），Android 是守护进程客户端（librime_jni 里实现）。
#pragma once
#include <string>

#include "logic/ai_backend.h"

namespace suzu::input::native {

logic::AiBackend & ai_backend();

// 日志目录（只含模型路径与耗时，不含输入内容）。Android 的推理在别的进程，这里可以什么都不做
void ai_set_log_dir(const std::string & dir);

}  // namespace suzu::input::native
