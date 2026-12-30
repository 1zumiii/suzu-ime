// C ABI 与输入引擎之间的接口：生命周期、配置读取、会话管理。实现在 hollow/entry.cpp，名字沿用早先的 rime_ 前缀。
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "backend/snapshot_builder.h"
#include "suzu_core.h"

struct SuzuCore;
struct SuzuSession;

namespace suzu::input {

struct RimeCoreState;
struct RimeSessionState;

struct RimeCoreStateDeleter {
    void operator()(RimeCoreState * p) const;
};
struct RimeSessionStateDeleter {
    void operator()(RimeSessionState * p) const;
};

using RimeCoreStatePtr = std::unique_ptr<RimeCoreState, RimeCoreStateDeleter>;
using RimeSessionStatePtr = std::unique_ptr<RimeSessionState, RimeSessionStateDeleter>;

// 核心生命周期
SuzuStatus rime_core_init(SuzuCore * core, RimeCoreStatePtr & out_state);
void rime_core_shutdown(RimeCoreState * state);

// 更新与同步
SuzuStatus rime_core_rebuild_index(RimeCoreState * state);
SuzuStatus rime_core_deploy(RimeCoreState * state, bool full_check);
SuzuDeployState rime_core_deploy_state(const RimeCoreState * state);
// 每次请求独立保存最终结果，避免后一次维护覆盖前一次结果。
struct UserSyncResult {
    std::atomic<SuzuStatus> status{SUZU_E_NOT_READY};
    bool manual = false;
};
SuzuStatus rime_core_sync_user_data(RimeCoreState * state, std::shared_ptr<UserSyncResult> result = {});
bool rime_core_is_maintaining(RimeCoreState * state);
// 离线同步在内存里交换词频，见 sync/folder_sync.h。任意线程，不要持有 rime_mu
SuzuStatus rime_core_exchange_words(RimeCoreState * state, const std::string * remote, std::string * before, std::string * after,
                                    uint64_t * tick);
void rime_core_settings_changed(RimeCoreState * state);   // 设置页保存后调用

// 配置与方案列表（输出 malloc 分配的 JSON 字符串，由 suzu_string_free 释放）
SuzuStatus rime_core_config_get_json(RimeCoreState * state, const char * config_id, const char * key,
                                     char ** out_json);
SuzuStatus rime_core_schema_list_json(RimeCoreState * state, char ** out_json);

// 用户词库误删词（commits < 0）查询与精确恢复
SuzuStatus rime_core_deleted_words_list_json(RimeCoreState * state, const char * query,
                                             int32_t offset, int32_t limit, char ** out_json);
SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState * state, const char * dict_name,
                                               const char * raw_code, const char * text, char ** out_json);

// 动态个人词汇的列表、删除与清空，见 suzu_core.h 的同名接口
SuzuStatus rime_core_phrases_list_json(RimeCoreState * state, const SuzuPhraseFilter * filter, int32_t offset, int32_t limit, char ** out_json);
SuzuStatus rime_core_phrases_remove(RimeCoreState * state, const char * items, int32_t * out_removed);
SuzuStatus rime_core_phrases_remove_matching(RimeCoreState * state, const SuzuPhraseFilter * filter, const char * keep, int32_t * out_removed);
SuzuStatus rime_core_phrases_clear(RimeCoreState * state);

// 超时补刷：引擎在后台算完超时的任务后调用（任意线程）。最近一次按键留下的组合仍可刷新时，发出 SUZU_EVENT_CANDIDATES_STALE
void rime_core_on_late_result(RimeCoreState * state);

// 当前 AI 状态（不含熔断覆盖；无 AI 构建时返回 SUZU_AI_DISABLED）
int32_t rime_core_ai_state();

// 会话生命周期与输入操作
RimeSessionStatePtr rime_session_create(RimeCoreState * core_state, SuzuSession * owner);
void rime_session_destroy(RimeCoreState * core_state, RimeSessionState * session_state);

SnapshotData rime_session_activate(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                   int32_t ctx_source, const std::string & ctx_text);
SnapshotData rime_session_deactivate(RimeCoreState * core_state, RimeSessionState * session_state,
                                     const SuzuSession * owner);
SnapshotData rime_session_process_key(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                      int32_t ctx_source, const std::string & ctx_text, int32_t keycode,
                                      int32_t modifiers);
SuzuStatus rime_session_command(RimeCoreState * core_state, RimeSessionState * session_state,
                                const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                int32_t ctx_source, const std::string & ctx_text, int32_t command,
                                const uint64_t * page_token, int32_t arg, SnapshotData & out_data);
SuzuStatus rime_session_commit_result(RimeCoreState * core_state, RimeSessionState * session_state, uint64_t commit_id, bool ok);
std::string rime_core_status_fields(RimeCoreState * state);   // 诊断 JSON 里输入引擎的字段
SnapshotData rime_session_snapshot(RimeCoreState * core_state, RimeSessionState * session_state);
SuzuStatus rime_session_set_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool value, SnapshotData & out_data);
SuzuStatus rime_session_get_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool * out_value);
SuzuStatus rime_session_select_schema(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const char * schema_id, SnapshotData & out_data);

}  // namespace suzu::input
