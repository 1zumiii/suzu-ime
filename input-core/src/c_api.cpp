// suzu_core.h 的实现。
//
// 当前是 T1（ime-105）的空壳：握手、句柄与快照的生命周期是真实的，输入相关的函数按“输入法
// 尚未接管按键”处理（按键一律交还宿主），其余返回 SUZU_E_NOT_IMPLEMENTED。
// T2（ime-106）接入 Rime 会话与推理，T3（ime-107）接入熔断与设置读写，均不改动头文件里的契约。
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>

#include "build_config.h"
#include "snapshot_builder.h"
#include "suzu_core.h"

#if defined(SUZU_HAS_RIME)
#include <rime_api.h>
#endif

using suzu::input::SnapshotData;

struct SuzuCore {
    std::string shared_data_dir;
    std::string user_data_dir;
    std::string log_dir;
    std::string state_dir;
    std::string app_name;
    std::string distribution_name;
    std::string distribution_code_name;
    std::string distribution_version;
    SuzuEventCallback event_callback = nullptr;
    void * event_user_data = nullptr;
};

struct SuzuSession {
    SuzuCore * core = nullptr;
    uint64_t serial = 0;
    std::unique_ptr<SnapshotData> last;   // 上一份快照的内容，用于计算 changed
    bool secure_input = false;
    std::string app_id;

    // 宿主上文可由前端的后台线程推入，单独加锁
    std::mutex ctx_mu;
    uint64_t ctx_generation = 0;
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;
};

namespace {

std::string copy_str(const char * s) { return s ? std::string(s) : std::string(); }

// 结构体至少要包含到 member 为止的字段
#define SUZU_HAS_FIELD(ptr, Type, member) \
    ((ptr)->struct_size >= offsetof(Type, member) + sizeof(((Type *)nullptr)->member))

#if defined(SUZU_HAS_RIME)
RimeApi * rime() { return rime_get_api(); }
#endif

// 按会话的当前状态生成一份快照（空壳：没有组合、没有候选）
SuzuStatus emit(SuzuSession * s, SnapshotData data, const SuzuSnapshot ** out) {
    if (!out) return SUZU_E_INVALID_ARGUMENT;
    *out = nullptr;
    const uint32_t changed = suzu::input::diff_changes(s->last.get(), data);
    const SuzuSnapshot * snap = suzu::input::build_snapshot(data, ++s->serial, changed);
    if (!snap) return SUZU_E_INTERNAL;
    data.commit_text.reset();   // 上屏文字只属于这一次，不参与下一次的比较
    s->last = std::make_unique<SnapshotData>(std::move(data));
    *out = snap;
    return SUZU_OK;
}

SnapshotData idle_state(const SuzuSession *) {
    SnapshotData d;
    d.ai_state = SUZU_AI_DISABLED;
    return d;
}

}  // namespace

// ------------------------------------------------------------------ 版本与握手

extern "C" SuzuStatus suzu_core_handshake(uint32_t client_abi_version, SuzuBuildInfo * out) {
    if (out) {
        if (out->struct_size < offsetof(SuzuBuildInfo, has_ai) + sizeof(bool)) return SUZU_E_INVALID_ARGUMENT;
        out->abi_version = SUZU_CORE_ABI_VERSION;
        out->core_version = SUZU_CORE_VERSION_STRING;
        out->git_commit = SUZU_GIT_COMMIT_STRING;
        out->librime_version = nullptr;
        out->has_rime = false;
#if defined(SUZU_HAS_RIME)
        if (RimeApi * api = rime()) {
            if (RIME_API_AVAILABLE(api, get_version)) out->librime_version = api->get_version();
            // librime-lua 被链接后，加载时就向 librime 注册了模块 "lua"
            out->has_rime = RIME_API_AVAILABLE(api, find_module) && api->find_module("lua") != nullptr;
        }
#endif
#if defined(SUZU_HAS_AI)
        out->has_ai = true;
#else
        out->has_ai = false;
#endif
    }
    return client_abi_version == SUZU_CORE_ABI_VERSION ? SUZU_OK : SUZU_E_ABI_MISMATCH;
}

extern "C" void suzu_string_free(char * s) { std::free(s); }

// ------------------------------------------------------------------ 核心实例

extern "C" SuzuStatus suzu_core_create(const SuzuCoreConfig * config, SuzuCore ** out_core) {
    if (!out_core) return SUZU_E_INVALID_ARGUMENT;
    *out_core = nullptr;
    if (!config || !SUZU_HAS_FIELD(config, SuzuCoreConfig, event_user_data)) return SUZU_E_INVALID_ARGUMENT;
    if (!config->shared_data_dir || !config->user_data_dir) return SUZU_E_INVALID_ARGUMENT;

    auto * core = new (std::nothrow) SuzuCore();
    if (!core) return SUZU_E_INTERNAL;
    core->shared_data_dir = copy_str(config->shared_data_dir);
    core->user_data_dir = copy_str(config->user_data_dir);
    core->log_dir = copy_str(config->log_dir);
    core->state_dir = config->state_dir ? copy_str(config->state_dir) : core->user_data_dir;
    core->app_name = copy_str(config->app_name);
    core->distribution_name = copy_str(config->distribution_name);
    core->distribution_code_name = copy_str(config->distribution_code_name);
    core->distribution_version = copy_str(config->distribution_version);
    core->event_callback = config->event_callback;
    core->event_user_data = config->event_user_data;
    *out_core = core;
    return SUZU_OK;
}

extern "C" void suzu_core_destroy(SuzuCore * core) { delete core; }

extern "C" void suzu_core_mark_planned_exit(SuzuCore *) {}

// ------------------------------------------------------------------ 部署

extern "C" SuzuStatus suzu_core_deploy(SuzuCore * core, bool) {
    return core ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuDeployState suzu_core_deploy_state(SuzuCore *) { return SUZU_DEPLOY_IDLE; }

extern "C" SuzuStatus suzu_core_sync_user_data(SuzuCore * core) {
    return core ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_core_config_get_json(SuzuCore * core, const char * config_id, const char *,
                                                char ** out_json) {
    if (out_json) *out_json = nullptr;
    return core && config_id && out_json ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_core_schema_list_json(SuzuCore * core, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return core && out_json ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

// ------------------------------------------------------------------ AI 状态与熔断

extern "C" SuzuStatus suzu_core_ai_get_status(SuzuCore * core, SuzuAiStatus * out) {
    if (!core || !out || !SUZU_HAS_FIELD(out, SuzuAiStatus, tripped_at_unix_ms)) return SUZU_E_INVALID_ARGUMENT;
    out->state = SUZU_AI_DISABLED;
    out->trip_reason = SUZU_TRIP_NONE;
    out->consecutive_crashes = 0;
    out->consecutive_timeouts = 0;
    out->tripped_at_unix_ms = 0;
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_core_ai_set_enabled(SuzuCore * core, bool) {
    return core ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_core_ai_reset_breaker(SuzuCore * core) {
    return core ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_core_diagnostics_json(SuzuCore * core, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return core && out_json ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

// ------------------------------------------------------------------ 会话与快照

extern "C" void suzu_snapshot_release(const SuzuSnapshot * snapshot) {
    std::free(const_cast<SuzuSnapshot *>(snapshot));
}

extern "C" SuzuStatus suzu_session_create(SuzuCore * core, SuzuSession ** out_session) {
    if (!out_session) return SUZU_E_INVALID_ARGUMENT;
    *out_session = nullptr;
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    auto * s = new (std::nothrow) SuzuSession();
    if (!s) return SUZU_E_INTERNAL;
    s->core = core;
    *out_session = s;
    return SUZU_OK;
}

extern "C" void suzu_session_destroy(SuzuSession * session) { delete session; }

extern "C" SuzuStatus suzu_session_activate(SuzuSession * session, const SuzuHostInfo * host,
                                            const SuzuSnapshot ** out_snapshot) {
    if (!session || !host || !SUZU_HAS_FIELD(host, SuzuHostInfo, secure_input)) return SUZU_E_INVALID_ARGUMENT;
    session->app_id = copy_str(host->app_id);
    session->secure_input = host->secure_input;
    return emit(session, idle_state(session), out_snapshot);
}

extern "C" SuzuStatus suzu_session_deactivate(SuzuSession * session, const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    return emit(session, idle_state(session), out_snapshot);
}

extern "C" SuzuStatus suzu_session_process_key(SuzuSession * session, int32_t, int32_t,
                                               const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    SnapshotData d = idle_state(session);
    d.handled = false;   // 空壳不接管按键
    return emit(session, std::move(d), out_snapshot);
}

extern "C" SuzuStatus suzu_session_command(SuzuSession * session, int32_t, int32_t,
                                           const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    return session ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_session_snapshot(SuzuSession * session, const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    return emit(session, session->last ? *session->last : idle_state(session), out_snapshot);
}

extern "C" SuzuStatus suzu_session_set_option(SuzuSession * session, const char * option, bool,
                                              const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    return session && option ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_session_get_option(SuzuSession * session, const char * option, bool * out_value) {
    return session && option && out_value ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_session_select_schema(SuzuSession * session, const char * schema_id,
                                                 const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    return session && schema_id ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_session_set_host_context(SuzuSession * session, const SuzuHostContext * context) {
    if (!session || !context || !SUZU_HAS_FIELD(context, SuzuHostContext, generation)) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(session->ctx_mu);
    if (context->generation < session->ctx_generation) return SUZU_OK;   // 比已收到的旧，丢弃
    session->ctx_generation = context->generation;
    session->ctx_source = context->source;
    session->ctx_text = context->source == SUZU_CONTEXT_NONE ? std::string() : copy_str(context->text_before_cursor);
    return SUZU_OK;
}

// ------------------------------------------------------------------ 设置

extern "C" SuzuStatus suzu_settings_describe_json(char ** out_json) {
    if (!out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}

extern "C" SuzuStatus suzu_settings_read_json(const char * user_data_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return user_data_dir && out_json ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}

extern "C" SuzuStatus suzu_settings_write_json(const char * user_data_dir, const char * changes_json,
                                               char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    return user_data_dir && changes_json ? SUZU_E_NOT_IMPLEMENTED : SUZU_E_INVALID_ARGUMENT;
}
