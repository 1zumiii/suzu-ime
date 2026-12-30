// backend/core_backend.h 的实现：每个入口绑好宿主上文、取锁，再交给后端。
#include <cstring>

#include "ai/ctxlink_host.h"
#include "api/core_internal.h"
#include "hollow/backend.h"
#include "logic/shared.h"
#include "platform/ctxlink.h"
#include "backend/core_state.h"
#include "util/json_lite.h"

namespace suzu::input {

SuzuStatus rime_core_init(SuzuCore * core, RimeCoreStatePtr & out_state) {
    out_state.reset(new RimeCoreState());
    out_state->core = core;
    hollow::start(out_state.get());
    return SUZU_OK;
}

void rime_core_shutdown(RimeCoreState * st) {
    if (st) hollow::shutdown(st);
}

SuzuStatus rime_core_rebuild_index(RimeCoreState * st) {
    if (!st) return SUZU_E_INVALID_ARGUMENT;
    hollow::rebuild(st, true);
    return SUZU_OK;
}

SuzuStatus rime_core_deploy(RimeCoreState * st, bool) {
    if (!st) return SUZU_E_INVALID_ARGUMENT;
    hollow::rebuild(st);
    return SUZU_OK;
}
SuzuDeployState rime_core_deploy_state(const RimeCoreState * st) { return st ? hollow::deploy_state(st) : SUZU_DEPLOY_IDLE; }
SuzuStatus rime_core_sync_user_data(RimeCoreState * st, std::shared_ptr<UserSyncResult> result) {
    return st ? hollow::start_sync(st, std::move(result)) : SUZU_E_INVALID_ARGUMENT;
}
SuzuStatus rime_core_exchange_words(RimeCoreState * st, const std::string * remote, std::string * before, std::string * after, uint64_t * tick) {
    if (!st) return SUZU_E_INVALID_ARGUMENT;
    hollow::wait_ready(st);
    return hollow::exchange_words(st, remote, before, after, tick);
}
bool rime_core_is_maintaining(RimeCoreState * st) { return st && (hollow::preparing(st) || hollow::syncing(st)); }
void rime_core_settings_changed(RimeCoreState * st) {
    if (st) hollow::settings_changed(st);
}

SuzuStatus rime_core_config_get_json(RimeCoreState * st, const char * config_id, const char * key, char ** out_json) {
    if (!st || !config_id || !out_json) return SUZU_E_INVALID_ARGUMENT;
    return hollow::config_get(st, config_id, key ? key : "", out_json);
}
SuzuStatus rime_core_schema_list_json(RimeCoreState * st, char ** out_json) {
    if (!st || !out_json) return SUZU_E_INVALID_ARGUMENT;
    std::string text;
    (void)hollow::schema_list(st, &text);
    *out_json = json::dup(text);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

RimeSessionStatePtr rime_session_create(RimeCoreState *, SuzuSession * owner) {
    RimeSessionStatePtr ss(new RimeSessionState());   // 会话到激活或按键时再建
    ss->owner = owner;
    return ss;
}

void rime_session_destroy(RimeCoreState * st, RimeSessionState * ss) {
    if (!st || !ss) return;
    ctxlink_unbind_session(ss->owner);
    std::lock_guard<std::mutex> lock(st->rime_mu);
    hollow::destroy_session(st, ss);
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (st->refresh_owner == ss->owner) st->refresh_owner = nullptr;
}

SnapshotData rime_session_activate(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner, const std::string & app_id,
                                   bool secure, int32_t ctx_source, const std::string & ctx_text) {
    ctxlink_bind_session(owner, app_id, secure, ctx_source, ctx_text, /*mark_fg_change=*/true);
    hollow::wait_ready(st);
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::activate(st, ss, {owner, app_id, secure});
}

SnapshotData rime_session_deactivate(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner) {
    ctxlink_unbind_session(owner);
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::deactivate(st, ss, owner);
}

SnapshotData rime_session_process_key(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner, const std::string & app_id,
                                      bool secure, int32_t ctx_source, const std::string & ctx_text, int32_t keycode, int32_t modifiers) {
    ctxlink_bind_session(owner, app_id, secure, ctx_source, ctx_text, /*mark_fg_change=*/false);
    hollow::wait_ready(st);
    std::lock_guard<std::mutex> lock(st->rime_mu);
    auto out = hollow::process_key(st, ss, {owner, app_id, secure}, keycode, modifiers);
    if (!out.composing || out.commit_text) ctxlink_end_composition();
    return out;
}

SuzuStatus rime_session_command(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner, const std::string & app_id,
                                bool secure, int32_t ctx_source, const std::string & ctx_text, int32_t command,
                                const uint64_t * page_token, int32_t arg, SnapshotData & out) {
    ctxlink_bind_session(owner, app_id, secure, ctx_source, ctx_text, /*mark_fg_change=*/false);
    std::lock_guard<std::mutex> lock(st->rime_mu);
    auto status = hollow::command(st, ss, {owner, app_id, secure}, command, page_token, arg, out);
    if (status == SUZU_OK && (!out.composing || out.commit_text)) ctxlink_end_composition();
    return status;
}

SuzuStatus rime_session_commit_result(RimeCoreState * st, RimeSessionState * ss, uint64_t commit_id, bool ok) {
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::commit_result(ss, commit_id, ok);
}

std::string rime_core_status_fields(RimeCoreState * st) {
    return st ? hollow::status_fields(st) : "\"input_engine\":\"none\"";   // “engine”是 AI 引擎的状态，不能重名
}

SnapshotData rime_session_snapshot(RimeCoreState * st, RimeSessionState * ss) {
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::snapshot(st, ss);
}

SuzuStatus rime_session_set_option(RimeCoreState * st, RimeSessionState * ss, const char * option, bool value, SnapshotData & out) {
    if (!option || !*option) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::set_option(st, ss, option, value, out);
}

SuzuStatus rime_session_get_option(RimeCoreState * st, RimeSessionState * ss, const char * option, bool * out) {
    if (!option || !*option || !out) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::get_option(st, ss, option, out);
}

SuzuStatus rime_session_select_schema(RimeCoreState * st, RimeSessionState * ss, const char * schema_id, SnapshotData & out) {
    if (!schema_id || !*schema_id) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(st->rime_mu);
    return hollow::select_schema(st, ss, schema_id, out);
}

}  // namespace suzu::input
