// suzu_core.h 里会话与快照部分的胶水层，只做组装与转发。
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <string>

#include "ai/ai_breaker.h"
#include "ai/ctxlink_host.h"
#include "api/core_internal.h"
#include "backend/core_backend.h"
#include "backend/snapshot_builder.h"
#include "suzu_core.h"

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"
#endif

using suzu::input::SnapshotData;

int32_t suzu::input::current_ai_state(const SuzuCore * core) {
    if (!core || !core->breaker) return SUZU_AI_DISABLED;
    const suzu::input::BreakerStatus b = core->breaker->status();
    if (!b.available || !b.user_enabled) return SUZU_AI_DISABLED;
    if (b.trip != suzu::input::BreakerTrip::None) return SUZU_AI_TRIPPED;
    if (b.busy) return SUZU_AI_BUSY;
#if defined(SUZU_HAS_AI)
    suzu::Engine & e = suzu::shared_engine();
    switch (e.state()) {
        case suzu::EngineState::Ready: return SUZU_AI_READY;
        case suzu::EngineState::Loading: return SUZU_AI_LOADING;
        case suzu::EngineState::Failed: return SUZU_AI_NO_MODEL;
        case suzu::EngineState::Disabled: return SUZU_AI_DISABLED;
        case suzu::EngineState::Idle:
            // 按需加载：配了模型就是下一次请求时加载（空闲卸载后也回到这里）。对用户来说
            // AI 可用，报“正常”。报“加载中”会让界面在空闲时一直显示加载中。
            {
                const std::string & mp = e.config().model_path;
                std::FILE * f = mp.empty() ? nullptr : std::fopen(mp.c_str(), "rb");
                if (!f) return SUZU_AI_NO_MODEL;   // 没选模型，或模型文件不在了
                std::fclose(f);
                return SUZU_AI_READY;
            }
    }
#endif
    return SUZU_AI_DISABLED;
}

namespace {

std::string copy_str(const char * s) { return s ? std::string(s) : std::string(); }

// 结构体至少要包含到 member 为止的字段
#define SUZU_HAS_FIELD(ptr, Type, member) \
    ((ptr)->struct_size >= offsetof(Type, member) + sizeof(((Type *)nullptr)->member))

void read_host_context(SuzuSession * s, int32_t & out_source, std::string & out_text) {
    std::lock_guard<std::mutex> lock(s->ctx_mu);
    out_source = s->ctx_source;
    out_text = s->ctx_text;
}

SuzuStatus emit(SuzuSession * s, SnapshotData data, const SuzuSnapshot ** out) {
    if (!out) return SUZU_E_INVALID_ARGUMENT;
    *out = nullptr;
    data.ai_state = suzu::input::current_ai_state(s->core);
    const uint32_t changed = suzu::input::diff_changes(s->last.get(), data);
    const SuzuSnapshot * snap = suzu::input::build_snapshot(data, ++s->serial, changed);
    if (!snap) return SUZU_E_INTERNAL;
    data.commit_id = 0;
    data.commit_text.reset();  // 上屏文字只属于这一次，不参与下一次的比较
    s->last = std::make_unique<SnapshotData>(std::move(data));
    *out = snap;
    return SUZU_OK;
}

}  // namespace

// ------------------------------------------------------------------ 会话与快照

extern "C" void suzu_snapshot_release(const SuzuSnapshot * snapshot) {
    std::free(const_cast<SuzuSnapshot *>(snapshot));
}

extern "C" SuzuStatus suzu_session_create(SuzuCore * core, SuzuSession ** out_session) {
    if (!out_session) return SUZU_E_INVALID_ARGUMENT;
    *out_session = nullptr;
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    auto s = std::unique_ptr<SuzuSession>(new (std::nothrow) SuzuSession());
    if (!s) return SUZU_E_INTERNAL;
    s->core = core;
    s->rime = suzu::input::rime_session_create(core->rime.get(), s.get());
    *out_session = s.release();
    return SUZU_OK;
}

extern "C" void suzu_session_destroy(SuzuSession * session) {
    if (!session) return;
    if (session->core) {
        suzu::input::rime_session_destroy(session->core->rime.get(), session->rime.get());
    }
    delete session;
}

extern "C" SuzuStatus suzu_session_activate(SuzuSession * session, const SuzuHostInfo * host,
                                            const SuzuSnapshot ** out_snapshot) {
    if (!session || !host || !SUZU_HAS_FIELD(host, SuzuHostInfo, secure_input)) return SUZU_E_INVALID_ARGUMENT;
    session->app_id = copy_str(host->app_id);
    {
        std::lock_guard<std::mutex> lock(session->ctx_mu);
        session->secure_input = host->secure_input;
        if (session->secure_input) {
            session->ctx_source = SUZU_CONTEXT_NONE;
            session->ctx_text.clear();
        }
    }
    if (session->core && session->core->breaker) {
        session->core->breaker->on_activate();  // 卡住的任务退出了，就在这里解除闸门
    }
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;
    read_host_context(session, ctx_source, ctx_text);
    SnapshotData data = suzu::input::rime_session_activate(session->core->rime.get(), session->rime.get(), session,
                                                           session->app_id, session->secure_input, ctx_source,
                                                           ctx_text);
    return emit(session, std::move(data), out_snapshot);
}

extern "C" SuzuStatus suzu_session_deactivate(SuzuSession * session, const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    SnapshotData data =
        suzu::input::rime_session_deactivate(session->core->rime.get(), session->rime.get(), session);
    return emit(session, std::move(data), out_snapshot);
}

extern "C" SuzuStatus suzu_session_process_key(SuzuSession * session, int32_t keycode, int32_t modifiers,
                                               const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;
    read_host_context(session, ctx_source, ctx_text);
    SnapshotData data = suzu::input::rime_session_process_key(
        session->core->rime.get(), session->rime.get(), session, session->app_id, session->secure_input, ctx_source,
        ctx_text, keycode, modifiers);
    return emit(session, std::move(data), out_snapshot);
}

extern "C" SuzuStatus suzu_session_command(SuzuSession * session, int32_t command, int32_t arg,
                                           const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    if (!session || !out_snapshot) return SUZU_E_INVALID_ARGUMENT;
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;
    read_host_context(session, ctx_source, ctx_text);
    SnapshotData data;
    SuzuStatus st = suzu::input::rime_session_command(session->core->rime.get(), session->rime.get(), session,
                                                      session->app_id, session->secure_input, ctx_source, ctx_text,
                                                      command, nullptr, arg, data);
    if (st != SUZU_OK) return st;
    return emit(session, std::move(data), out_snapshot);
}

extern "C" SuzuStatus suzu_session_snapshot(SuzuSession * session, const SuzuSnapshot ** out_snapshot) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    SnapshotData data = suzu::input::rime_session_snapshot(session->core->rime.get(), session->rime.get());
    return emit(session, std::move(data), out_snapshot);
}

extern "C" SuzuStatus suzu_session_set_option(SuzuSession * session, const char * option, bool value,
                                              const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    if (!session || !option) return SUZU_E_INVALID_ARGUMENT;
    SnapshotData data;
    SuzuStatus st =
        suzu::input::rime_session_set_option(session->core->rime.get(), session->rime.get(), option, value, data);
    if (st != SUZU_OK) return st;
    if (out_snapshot) return emit(session, std::move(data), out_snapshot);
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_session_get_option(SuzuSession * session, const char * option, bool * out_value) {
    if (!session || !option || !out_value) return SUZU_E_INVALID_ARGUMENT;
    return suzu::input::rime_session_get_option(session->core->rime.get(), session->rime.get(), option, out_value);
}

extern "C" SuzuStatus suzu_session_select_schema(SuzuSession * session, const char * schema_id,
                                                 const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    if (!session || !schema_id) return SUZU_E_INVALID_ARGUMENT;
    SnapshotData data;
    SuzuStatus st =
        suzu::input::rime_session_select_schema(session->core->rime.get(), session->rime.get(), schema_id, data);
    if (st != SUZU_OK) return st;
    if (out_snapshot) return emit(session, std::move(data), out_snapshot);
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_session_set_host_context(SuzuSession * session, const SuzuHostContext * context) {
    if (!session || !context || !SUZU_HAS_FIELD(context, SuzuHostContext, generation)) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(session->ctx_mu);
    if (context->generation < session->ctx_generation) return SUZU_OK;  // 比已收到的旧，丢弃
    session->ctx_generation = context->generation;
    session->ctx_source = session->secure_input ? SUZU_CONTEXT_NONE : context->source;
    session->ctx_text =
        session->ctx_source == SUZU_CONTEXT_NONE ? std::string() : copy_str(context->text_before_cursor);
    suzu::input::ctxlink_update_host_context(session, session->secure_input, session->ctx_source, session->ctx_text);
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_session_page_command(SuzuSession * session, int32_t command, uint64_t page_token, int32_t index,
                                                const SuzuSnapshot ** out_snapshot) {
    if (out_snapshot) *out_snapshot = nullptr;
    if (!session || !out_snapshot) return SUZU_E_INVALID_ARGUMENT;
    if (command != SUZU_CMD_SELECT && command != SUZU_CMD_HIGHLIGHT && command != SUZU_CMD_FORGET) return SUZU_E_INVALID_ARGUMENT;
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;
    read_host_context(session, ctx_source, ctx_text);
    SnapshotData data;
    const SuzuStatus st = suzu::input::rime_session_command(session->core->rime.get(), session->rime.get(), session, session->app_id,
                                                            session->secure_input, ctx_source, ctx_text, command, &page_token, index, data);
    return st == SUZU_OK ? emit(session, std::move(data), out_snapshot) : st;
}

extern "C" SuzuStatus suzu_session_commit_result(SuzuSession * session, uint64_t commit_id, bool ok) {
    if (!session) return SUZU_E_INVALID_ARGUMENT;
    return commit_id ? suzu::input::rime_session_commit_result(session->core->rime.get(), session->rime.get(), commit_id, ok) : SUZU_OK;
}
