// Suzu 原生候选流水线在 Trime 里的接入（ime-140，对应 macOS 的 input-core/src/rime/rime_backend.cpp）：
// 方案里挂的是原生占位组件时，按键先经 NativeSession（input-core/src/native/session.h），候选、选词、删词、
// 翻页与上屏文字都以 Suzu 的列表为准；方案还挂着 Lua 组件时 NativeSession 不建，全部照原样走 Rime。
// 所有函数都在 Rime 线程上调用。
#pragma once

#include <rime_api.h>

#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "helper-types.h"

namespace suzu_jni {

// 注册原生占位组件，在 Rime initialize 之后、创建会话之前调用
void register_components();
// 推理后端与日志的进程内初始化（Rime 用户目录）
void global_init(const std::string& user_dir);
// Rime 会话销毁之前调用（断开挂在 Rime 上下文上的通知）
void drop();

bool process_key(RimeSessionId id, int keycode, int mask);
bool simulate_key_sequence(RimeSessionId id, const std::string& sequence);
bool select_candidate(RimeSessionId id, size_t index, bool global);
bool delete_candidate(RimeSessionId id, size_t index, bool global);
bool change_page(RimeSessionId id, bool backward);

// 上屏文字（取走）：Rime 的上屏加上 Suzu 自己上屏的文字
std::unique_ptr<CommitProto> commit(RimeSessionId id);
// 组合与（可选）当前页菜单
std::unique_ptr<ContextProto> context(RimeSessionId id, bool include_menu);
std::vector<CandidateProto> candidates(RimeSessionId id, int start, int limit);
// (数量，不确定时为 -1；高亮下标；前 limit 个候选)
std::tuple<int, int, std::vector<CandidateProto>> bulk_candidates(RimeSessionId id, int limit);

}  // namespace suzu_jni
