// 守护进程客户端的 AiBackend 实现：语义与“LuaBackend 包着 librime_llm.so 的 Lua 模块”逐项一致，但不经 Lua。
// 推理在独立进程（rimellmd 或应用内推理服务），这里通过 client_core 的 IPC 与它通信；连不上时立即失败，候选保持原顺序。
#pragma once

#include <string>

#include "logic/ai_backend.h"

namespace suzu::client {

// 进程内唯一的守护进程后端（与 client_core 的连接单例对应）。
suzu::logic::AiBackend & daemon_backend();

// 守护进程的令牌目录（<dir>/llm_token 所在目录）与端口。对应原 Lua 里写的 rime_llm.log_dir 与 rime_llm.port；
// 宿主在使用后端之前设置。port <= 0 时保持默认端口（17920）不变
void daemon_set_endpoint(const std::string & token_dir, int port = 0);

}  // namespace suzu::client
