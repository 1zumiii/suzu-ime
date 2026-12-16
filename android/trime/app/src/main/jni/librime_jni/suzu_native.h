// Suzu 原生候选管线在 Trime 里的接入（ime-140，对应 macOS 的 input-core/src/rime/rime_backend.cpp）：
// 按键先经 NativeSession（input-core/src/native/session.h），候选、选词、删词、翻页与上屏文字都以 Suzu 的列表为准。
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
// 候选长按菜单的置顶、隐藏、降频（NativeSession::act_at）；没有原生会话时返回 false
bool candidate_action(RimeSessionId id, size_t index, const std::string& action);
bool change_page(RimeSessionId id, bool backward);

// 上屏文字（取走）：Rime 的上屏加上 Suzu 自己上屏的文字
std::unique_ptr<CommitProto> commit(RimeSessionId id);
// 组合与（可选）当前页菜单
std::unique_ptr<ContextProto> context(RimeSessionId id, bool include_menu);
std::vector<CandidateProto> candidates(RimeSessionId id, int start, int limit);
// (数量，不确定时为 -1；高亮下标；前 limit 个候选)
std::tuple<int, int, std::vector<CandidateProto>> bulk_candidates(RimeSessionId id, int limit);

// 补刷安全校验：当前原生会话是否未被用户操作过（第一页、高亮首位、无 pending_prefix）及当前组字代次
bool untouched(RimeSessionId id);
int64_t compose_generation(RimeSessionId id);
// 宿主发生组字外编辑（退格/删除/光标跳转/切输入框等），令会话历史与公式语义上文失效
void host_edit(RimeSessionId id, int kind, int count);
// 造词工坊规则校验与预览 JSON（与核心共用同一套逻辑）
std::string validate_formula_yaml(const std::string& yaml);

// 维护或退出前释放删词查询持有的词库句柄与缓存
void release_deleted_words_state();
// 查询用户词库与强制删词表中的已删除词条，返回 JSON（含 status / entries / total / all_total / readonly / any_readonly）
std::string deleted_words_list_json(const std::string& user_dir, const std::string& query, int offset, int limit);
// 按词库 + raw_code + text 精确恢复一条已删除词条，返回 JSON（含 status / restored / already_restored / readonly / error）
std::string deleted_word_restore_json(const std::string& user_dir, const std::string& dict_name,
                                      const std::string& raw_code, const std::string& text);

}  // namespace suzu_jni
