// 业务层（core/logic）的推理后端：直接调进程内引擎 suzu::shared_engine() 与宿主上文 ctxlink，不经 Lua。
// 语义与 Lua 模块 rime_llm（core/lua/rime_llm_module.cpp）加 LuaBackend（core/lua/logic_binding.cpp）逐项一致：
// 时限 40/70 ms 可改、超时计数、get_scores 取最近一次成功打分、属性的写法与取值规则。
#pragma once

#include <string>

#include "logic/ai_backend.h"

namespace suzu::input {

suzu::logic::AiBackend & inproc_backend();

// 与 suzu_core.lua 设置 rime_llm.log_dir 相同：日志写进用户目录（只含模型路径与耗时，不含输入内容）
void inproc_set_log_dir(const std::string & dir);

}  // namespace suzu::input
