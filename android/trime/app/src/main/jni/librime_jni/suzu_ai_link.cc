// 原生流水线的推理后端（input-core/src/native/ai_link.h）：Android 上推理在守护进程或应用内推理服务里，经客户端连接调用
#include "client/daemon_backend.h"
#include "native/ai_link.h"

namespace suzu::input::native {

logic::AiBackend& ai_backend() { return suzu::client::daemon_backend(); }

// 与原 suzu_core.lua 写 rime_llm.log_dir 相同：连接令牌（llm_token）在 Rime 用户目录里
void ai_set_log_dir(const std::string& dir) { suzu::client::daemon_set_endpoint(dir); }

}  // namespace suzu::input::native
