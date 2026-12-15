// suzu_core.h 的 C ABI 胶水层。
//
// Rime 会话、部署、快照与宿主上文拆在 rime_backend.cpp / ctxlink_host.cpp（T2，ime-106），
// AI 熔断、事件队列与设置读写拆在 ai_breaker.cpp / event_queue.cpp / settings.cpp（T3，ime-107），
// 本文件只做组装与转发。
#include <cstdio>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <string>

#include "ai/ai_breaker.h"
#include "build_config.h"
#include "api/core_internal.h"
#include "ai/ctxlink_host.h"
#include "api/event_queue.h"
#include "util/json_lite.h"
#include "logic/formula_variants.h"
#include "rime/rime_backend.h"
#include "settings/migration/migration_manager.h"
#include "settings/models/model_manager.h"
#include "settings/pleroma.h"
#include "settings/settings.h"
#include "dicts/dict_pack.h"
#include "dicts/user_dicts.h"
#include "rime/snapshot_builder.h"
#include "suzu_core.h"

#if defined(SUZU_HAS_RIME)
#include <rime_api.h>
#endif
#if defined(SUZU_HAS_AI)
#include "logic/runtime_overrides.h"
#include "runtime/cursor_swap.h"
#include "runtime/engine.h"
#endif

using suzu::input::SnapshotData;

namespace {

const char * const kCrashBreakerSetting = "suzu_ai/crash_breaker";   // 崩溃熔断开关，见 settings.cpp

std::string copy_str(const char * s) { return s ? std::string(s) : std::string(); }

// 结构体至少要包含到 member 为止的字段
#define SUZU_HAS_FIELD(ptr, Type, member) \
    ((ptr)->struct_size >= offsetof(Type, member) + sizeof(((Type *)nullptr)->member))

#if defined(SUZU_HAS_RIME)
RimeApi * rime() { return rime_get_api(); }
#endif

void read_host_context(SuzuSession * s, int32_t & out_source, std::string & out_text) {
    std::lock_guard<std::mutex> lock(s->ctx_mu);
    out_source = s->ctx_source;
    out_text = s->ctx_text;
}

int32_t current_ai_state(const SuzuCore * core) {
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

SuzuStatus emit(SuzuSession * s, SnapshotData data, const SuzuSnapshot ** out) {
    if (!out) return SUZU_E_INVALID_ARGUMENT;
    *out = nullptr;
    data.ai_state = current_ai_state(s->core);
    const uint32_t changed = suzu::input::diff_changes(s->last.get(), data);
    const SuzuSnapshot * snap = suzu::input::build_snapshot(data, ++s->serial, changed);
    if (!snap) return SUZU_E_INTERNAL;
    data.commit_text.reset();  // 上屏文字只属于这一次，不参与下一次的比较
    s->last = std::make_unique<SnapshotData>(std::move(data));
    *out = snap;
    return SUZU_OK;
}

suzu::input::BreakerOutcome to_breaker(int outcome) {
#if defined(SUZU_HAS_AI)
    switch ((suzu::WaitOutcome)outcome) {
        case suzu::WaitOutcome::Ok: return suzu::input::BreakerOutcome::Ok;
        case suzu::WaitOutcome::Timeout: return suzu::input::BreakerOutcome::Timeout;
        case suzu::WaitOutcome::Deferred: return suzu::input::BreakerOutcome::Deferred;
        case suzu::WaitOutcome::Other: break;
    }
#else
    (void)outcome;
#endif
    return suzu::input::BreakerOutcome::Other;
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
            out->has_rime = true;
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

    auto core = std::unique_ptr<SuzuCore>(new (std::nothrow) SuzuCore());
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
    core->events = std::make_unique<suzu::input::EventQueue>(core->event_callback, core->event_user_data);

    // AI 熔断：先读状态再放行模型请求，上一次在 AI 开着时崩溃的，这里就记上
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(core->state_dir), ec);
#if defined(SUZU_HAS_AI)
    const bool ai_available = true;
#else
    const bool ai_available = false;
#endif
    suzu::input::AiBreaker::Hooks hooks;
#if defined(SUZU_HAS_AI)
    hooks.apply = [](bool allowed) { suzu::shared_engine().set_enabled(allowed); };
    hooks.pause = [](int64_t ms) { suzu::shared_engine().pause_for((double)ms); };
    hooks.set_fault = [](bool on) { suzu::shared_engine().set_fault(on); };
    hooks.stall_ms = [] { return suzu::shared_engine().stall_ms(); };
    hooks.job_running = [] { return suzu::shared_engine().job_running(); };
#endif
    suzu::input::EventQueue * events = core->events.get();
    hooks.changed = [events] { events->post(SUZU_EVENT_AI_STATE_CHANGED); };
    suzu::input::BreakerPolicy policy;
    policy.crash_trip = suzu::input::settings::read_bool(core->user_data_dir, kCrashBreakerSetting, false);
    core->breaker = std::make_unique<suzu::input::AiBreaker>(
        core->state_dir, std::string(SUZU_CORE_VERSION_STRING) + "-" + SUZU_GIT_COMMIT_STRING, ai_available,
        policy, std::move(hooks));
    core->breaker->start();  // 状态目录不可写时熔断只在本进程内有效，不影响创建
#if defined(SUZU_HAS_AI)
    suzu::input::AiBreaker * breaker = core->breaker.get();
    suzu::shared_engine().set_wait_observer([breaker](suzu::WaitOutcome o) { breaker->on_outcome(to_breaker((int)o)); });
#endif

    SuzuStatus st = suzu::input::rime_core_init(core.get(), core->rime);
    if (st != SUZU_OK) {
#if defined(SUZU_HAS_AI)
        suzu::shared_engine().set_wait_observer(nullptr);
#endif
        core->breaker->clean_exit();
        core->events->stop();
        return st;
    }

#if defined(SUZU_HAS_AI)
    // 超时补刷：模型结果超时后在后台算完时，通知前端重算候选
    suzu::input::RimeCoreState * rime_state = core->rime.get();
    suzu::shared_engine().set_late_result_observer([rime_state] { suzu::input::rime_core_on_late_result(rime_state); });
#endif
    *out_core = core.release();
    return SUZU_OK;
}

extern "C" void suzu_core_destroy(SuzuCore * core) {
    if (!core) return;
#if defined(SUZU_HAS_AI)
    suzu::shared_engine().set_late_result_observer(nullptr);
#endif
    suzu::input::rime_core_shutdown(core->rime.get());
#if defined(SUZU_HAS_AI)
    suzu::shared_engine().set_wait_observer(nullptr);
    suzu::shared_engine().shutdown();
#endif
    if (core->breaker) core->breaker->clean_exit();
    if (core->events) core->events->stop();
    delete core;
}

extern "C" void suzu_core_mark_planned_exit(SuzuCore * core) {
    if (core && core->breaker) core->breaker->mark_planned_exit();
}

// ------------------------------------------------------------------ 部署

extern "C" SuzuStatus suzu_core_deploy(SuzuCore * core, bool full_check) {
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    return suzu::input::rime_core_deploy(core->rime.get(), full_check);
}

extern "C" SuzuDeployState suzu_core_deploy_state(SuzuCore * core) {
    if (!core) return SUZU_DEPLOY_IDLE;
    return suzu::input::rime_core_deploy_state(core->rime.get());
}

extern "C" SuzuStatus suzu_core_sync_user_data(SuzuCore * core) {
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    return suzu::input::rime_core_sync_user_data(core->rime.get());
}

extern "C" bool suzu_core_is_maintaining(SuzuCore * core) {
    if (!core) return false;
    return suzu::input::rime_core_is_maintaining(core->rime.get());
}

extern "C" SuzuStatus suzu_core_config_get_json(SuzuCore * core, const char * config_id, const char * key,
                                                char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!core || !config_id || !out_json) return SUZU_E_INVALID_ARGUMENT;
    return suzu::input::rime_core_config_get_json(core->rime.get(), config_id, key, out_json);
}

extern "C" SuzuStatus suzu_core_schema_list_json(SuzuCore * core, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!core || !out_json) return SUZU_E_INVALID_ARGUMENT;
    return suzu::input::rime_core_schema_list_json(core->rime.get(), out_json);
}

// ------------------------------------------------------------------ AI 状态与熔断

extern "C" SuzuStatus suzu_core_ai_get_status(SuzuCore * core, SuzuAiStatus * out) {
    if (!core || !out || !SUZU_HAS_FIELD(out, SuzuAiStatus, tripped_at_unix_ms)) return SUZU_E_INVALID_ARGUMENT;
    const suzu::input::BreakerStatus b = core->breaker->status();
    out->state = current_ai_state(core);
    out->trip_reason = (int32_t)b.trip;
    out->consecutive_crashes = b.consecutive_crashes;
    out->consecutive_timeouts = b.consecutive_timeouts;
    out->tripped_at_unix_ms = b.trip != suzu::input::BreakerTrip::None ? b.tripped_at_unix_ms : 0;
    if (SUZU_HAS_FIELD(out, SuzuAiStatus, busy_until_unix_ms)) out->busy_until_unix_ms = b.busy ? b.busy_until_unix_ms : 0;
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_core_ai_set_enabled(SuzuCore * core, bool enabled) {
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    core->breaker->set_user_enabled(enabled);
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_core_ai_reset_breaker(SuzuCore * core) {
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    core->breaker->reset();
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_core_diagnostics_json(SuzuCore * core, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!core || !out_json) return SUZU_E_INVALID_ARGUMENT;
    std::string j = "{\"breaker\":" + core->breaker->diagnostics_json();
#if defined(SUZU_HAS_AI)
    j += ",\"engine\":{" + suzu::shared_engine().status_fields() + "}";
#endif
    j += "}";
    *out_json = suzu::input::json::dup(j);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

// ------------------------------------------------------------------ 会话与快照

extern "C" void suzu_snapshot_release(const SuzuSnapshot * snapshot) {
    std::free(const_cast<SuzuSnapshot *>(snapshot));
}

// ------------------------------------------------------------------ 光标换词

extern "C" SuzuStatus suzu_core_cursor_swap(SuzuCore * core, const char * text, int32_t cursor, char ** out_lines) {
    if (out_lines) *out_lines = nullptr;
    if (!core || !text || !out_lines || cursor < 0) return SUZU_E_INVALID_ARGUMENT;
#if defined(SUZU_HAS_AI)
    // 光标换词是可放弃的后台功能：同一时刻只跑最新的一个查询，旧查询排队中的打分立即撤掉；
    // 整次查询有绝对期限，过期后不再发新的打分（已经在算的一批算完才释放）
    constexpr double kScoreBudgetMs = 300;
    constexpr auto kTotalBudget = std::chrono::milliseconds(500);
    const uint64_t gen = ++core->swap_gen;
    suzu::shared_engine().drop_background_jobs();
    std::unique_lock<std::mutex> one(core->swap_mu);
    if (core->swap_gen.load() != gen) return SUZU_E_NOT_READY;
    const auto deadline = std::chrono::steady_clock::now() + kTotalBudget;
    auto alive = [core, gen, deadline] {
        return core->swap_gen.load() == gen && std::chrono::steady_clock::now() < deadline;
    };
    std::vector<suzu::SwapOption> opts =
        suzu::cursor_swap_offer(suzu::shared_engine(), text, cursor, kScoreBudgetMs, alive, deadline);
    if (core->swap_gen.load() != gen) return SUZU_E_NOT_READY;
    std::string out;
    for (const auto & o : opts) {
        out += std::to_string(o.start) + "\t" + std::to_string(o.end) + "\t" +
               (o.scored ? suzu::input::json::number(o.margin) : std::string("-")) + "\t" + o.text + "\n";
    }
    *out_lines = suzu::input::json::dup(out);
    return *out_lines ? SUZU_OK : SUZU_E_INTERNAL;
#else
    (void)text;
    (void)cursor;
    return SUZU_E_NOT_IMPLEMENTED;
#endif
}

extern "C" void suzu_core_cursor_swap_cancel(SuzuCore * core) {
    if (!core) return;
    ++core->swap_gen;
#if defined(SUZU_HAS_AI)
    suzu::shared_engine().drop_background_jobs();
#endif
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
                                                      command, arg, data);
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

// ------------------------------------------------------------------ 设置

extern "C" SuzuStatus suzu_formula_validate_json(const char * yaml_utf8, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!yaml_utf8 || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j = suzu::logic::formula_validate_json(yaml_utf8);
        *out_json = suzu::input::json::dup(j);
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_settings_describe_json(char ** out_json) {
    if (!out_json) return SUZU_E_INVALID_ARGUMENT;
    namespace st = suzu::input::settings;
    st::DeviceAvailability av;
#if defined(SUZU_HAS_AI)
    // 硬件加速：没编入 GPU 后端的构建（macOS、Android、不带 Vulkan 的 Windows 构建）不列出；
    // 编入了就检测一次设备（第一次会初始化 Vulkan，之后用缓存），没有可用独显时置灰
    if (!suzu::gpu_backend_compiled()) {
        av.hidden.push_back(st::kHwAccelPath);
    } else if (!suzu::gpu_probe().supported) {
        av.unavailable.emplace_back(st::kHwAccelPath,
                                    "当前设备不满足要求：需要支持 Vulkan、显存 1 GB 以上的独立显卡。");
    }
#else
    av.hidden.push_back(st::kHwAccelPath);
#endif
    *out_json = suzu::input::json::dup(st::describe_json(av));
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

extern "C" SuzuStatus suzu_settings_read_json(const char * user_data_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!user_data_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::settings::read_json(user_data_dir, &j);
        if (st != SUZU_OK) return st;
        *out_json = suzu::input::json::dup(j);
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_settings_write_json(const char * user_data_dir, const char * changes_json,
                                               char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    if (!user_data_dir || !changes_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string errors;
        SuzuStatus st = suzu::input::settings::write_json(user_data_dir, changes_json, &errors);
        if (st == SUZU_E_VALIDATION && out_errors_json) *out_errors_json = suzu::input::json::dup(errors);
#if defined(SUZU_HAS_AI)
        if (st == SUZU_OK) suzu::logic::RuntimeOverrides::notify_changed();
#endif
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_library_json(const char * user_data_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!user_data_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::pleroma::library_json(user_data_dir, &j);
        if (st == SUZU_OK) *out_json = suzu::input::json::dup(j);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_read_json(const char * user_data_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!user_data_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::pleroma::read_json(user_data_dir, &j);
        if (st == SUZU_OK) *out_json = suzu::input::json::dup(j);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_write_json(const char * user_data_dir, const char * changes_json,
                                              char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    if (!user_data_dir || !changes_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string errors;
        SuzuStatus st = suzu::input::pleroma::write_json(user_data_dir, changes_json, &errors);
        if (st == SUZU_E_VALIDATION && out_errors_json) *out_errors_json = suzu::input::json::dup(errors);
#if defined(SUZU_HAS_AI)
        if (st == SUZU_OK) suzu::logic::RuntimeOverrides::notify_changed();
#endif
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_remove_json(const char * user_data_dir, const char * model_id,
                                               char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    if (!user_data_dir || !model_id) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string errors;
        SuzuStatus st = suzu::input::pleroma::remove_json(user_data_dir, model_id, &errors);
        if (st != SUZU_OK && out_errors_json && !errors.empty()) *out_errors_json = suzu::input::json::dup(errors);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_library_json_ex(const char * user_data_dir, const char * catalog_path,
                                                   const char * models_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!user_data_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::pleroma::library_json(user_data_dir, catalog_path ? catalog_path : "",
                                                           models_dir ? models_dir : "", &j);
        if (st == SUZU_OK) *out_json = suzu::input::json::dup(j);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_read_json_ex(const char * user_data_dir, const char * catalog_path,
                                                const char * models_dir, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!user_data_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::pleroma::read_json(user_data_dir, catalog_path ? catalog_path : "",
                                                        models_dir ? models_dir : "", &j);
        if (st == SUZU_OK) *out_json = suzu::input::json::dup(j);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_pleroma_write_json_ex(const char * user_data_dir, const char * catalog_path,
                                                 const char * models_dir, const char * changes_json,
                                                 char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    if (!user_data_dir || !changes_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string errors;
        SuzuStatus st = suzu::input::pleroma::write_json(user_data_dir, catalog_path ? catalog_path : "",
                                                         models_dir ? models_dir : "", changes_json, &errors);
        if (st == SUZU_E_VALIDATION && out_errors_json) *out_errors_json = suzu::input::json::dup(errors);
#if defined(SUZU_HAS_AI)
        if (st == SUZU_OK) suzu::logic::RuntimeOverrides::notify_changed();
#endif
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" int suzu_pleroma_references(const char * user_data_dir, const char * path) {
    try {
        return user_data_dir && path && suzu::input::pleroma::references(user_data_dir, path);
    } catch (...) {
        return 1;
    }
}

extern "C" SuzuStatus suzu_pleroma_remove_json_ex(const char * user_data_dir, const char * catalog_path,
                                                  const char * models_dir, const char * model_id,
                                                  char ** out_errors_json) {
    if (out_errors_json) *out_errors_json = nullptr;
    if (!user_data_dir || !model_id) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string errors;
        SuzuStatus st = suzu::input::pleroma::remove_json(user_data_dir, catalog_path ? catalog_path : "",
                                                          models_dir ? models_dir : "", model_id, &errors);
        if (st != SUZU_OK && out_errors_json && !errors.empty()) *out_errors_json = suzu::input::json::dup(errors);
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_core_reload_settings(SuzuCore * core) {
    if (!core) return SUZU_E_INVALID_ARGUMENT;
    if (core->breaker)
        core->breaker->set_crash_trip(suzu::input::settings::read_bool(core->user_data_dir, kCrashBreakerSetting, false));
#if defined(SUZU_HAS_AI)
    suzu::logic::RuntimeOverrides::notify_changed();
#endif
    return SUZU_OK;
}

// ------------------------------------------------------------------ 用户导入词库

namespace {

template <typename F>
SuzuStatus dicts_call(char ** out_json, F && f) {
    if (!out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
    try {
        std::string j;
        SuzuStatus st = f(&j);
        if (!j.empty()) {
            *out_json = suzu::input::json::dup(j);
            if (!*out_json) return SUZU_E_INTERNAL;
        }
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

}  // namespace

extern "C" SuzuStatus suzu_dicts_preview_json(const char * user_data_dir, const char * shared_data_dir,
                                              const char * file_path, char ** out_json) {
    if (!user_data_dir || !shared_data_dir || !file_path) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dicts::preview(user_data_dir, shared_data_dir, file_path, j);
    });
}

extern "C" SuzuStatus suzu_dicts_commit_json(const char * user_data_dir, const char * shared_data_dir,
                                             const char * token, const char * options_json, char ** out_json) {
    if (!user_data_dir || !shared_data_dir || !token) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dicts::commit(user_data_dir, shared_data_dir, token, options_json ? options_json : "", j);
    });
}

extern "C" SuzuStatus suzu_dicts_list_json(const char * user_data_dir, char ** out_json) {
    if (!user_data_dir) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) { return suzu::input::dicts::list(user_data_dir, j); });
}

extern "C" SuzuStatus suzu_dicts_update_json(const char * user_data_dir, const char * shared_data_dir,
                                             const char * dict_id, const char * changes_json, char ** out_json) {
    if (!user_data_dir || !shared_data_dir || !dict_id || !changes_json) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dicts::update(user_data_dir, shared_data_dir, dict_id, changes_json, j);
    });
}

extern "C" SuzuStatus suzu_dicts_entries_json(const char * user_data_dir, const char * scope, const char * filter,
                                              const char * query, int32_t offset, int32_t limit, char ** out_json) {
    if (!user_data_dir || !scope) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dicts::entries(user_data_dir, scope, filter ? filter : "all", query ? query : "", offset,
                                           limit, j);
    });
}

extern "C" SuzuStatus suzu_dicts_set_reading_json(const char * user_data_dir, const char * shared_data_dir,
                                                  const char * scope, const char * word, const char * old_reading,
                                                  const char * new_reading, char ** out_json) {
    if (!user_data_dir || !shared_data_dir || !scope || !word || !old_reading || !new_reading)
        return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dicts::set_reading(user_data_dir, shared_data_dir, scope, word, old_reading, new_reading, j);
    });
}

extern "C" SuzuStatus suzu_dict_pack_status_json(const char * user_data_dir, const char * shared_data_dir,
                                                 char ** out_json) {
    if (!user_data_dir || !shared_data_dir) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dict_pack::status(user_data_dir, shared_data_dir, j);
    });
}

extern "C" SuzuStatus suzu_dict_pack_install_json(const char * user_data_dir, const char * shared_data_dir,
                                                  const char * staging_dir, char ** out_json) {
    if (!user_data_dir || !shared_data_dir || !staging_dir) return SUZU_E_INVALID_ARGUMENT;
    return dicts_call(out_json, [&](std::string * j) {
        return suzu::input::dict_pack::install(user_data_dir, shared_data_dir, staging_dir, j);
    });
}

// ------------------------------------------------------------------ 模型与迁移

extern "C" SuzuStatus suzu_models_catalog_json(const char * catalog_path,
                                               const char * models_dir,
                                               const char * user_data_dir,
                                               char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!catalog_path || !models_dir || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        std::string j;
        SuzuStatus st = suzu::input::models::catalog_json(
            catalog_path, models_dir, copy_str(user_data_dir), &j);
        if (st != SUZU_OK) return st;
        *out_json = suzu::input::json::dup(j);
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_models_install_staged(const char * catalog_path,
                                                 const char * model_id,
                                                 const char * staged_model_path,
                                                 const char * staged_vocab_path,
                                                 const char * models_dir,
                                                 const char * user_data_dir,
                                                 char ** out_error_json) {
    if (out_error_json) *out_error_json = nullptr;
    if (!catalog_path || !model_id || !staged_model_path || !models_dir) {
        return SUZU_E_INVALID_ARGUMENT;
    }
    try {
        std::string err;
        SuzuStatus st = suzu::input::models::install_staged(
            catalog_path, model_id, staged_model_path, copy_str(staged_vocab_path),
            models_dir, copy_str(user_data_dir), &err);
        if (st != SUZU_OK && out_error_json && !err.empty()) {
            *out_error_json = suzu::input::json::dup(err);
        }
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_models_activate(const char * catalog_path,
                                           const char * model_id,
                                           const char * models_dir,
                                           const char * user_data_dir,
                                           char ** out_error_json) {
    if (out_error_json) *out_error_json = nullptr;
    if (!catalog_path || !model_id || !models_dir || !user_data_dir) {
        return SUZU_E_INVALID_ARGUMENT;
    }
    try {
        std::string err;
        SuzuStatus st = suzu::input::models::activate(
            catalog_path, model_id, models_dir, user_data_dir, &err);
        if (st != SUZU_OK && out_error_json && !err.empty()) {
            *out_error_json = suzu::input::json::dup(err);
        }
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_models_remove(const char * catalog_path,
                                         const char * model_id,
                                         const char * models_dir,
                                         const char * user_data_dir,
                                         char ** out_error_json) {
    if (out_error_json) *out_error_json = nullptr;
    if (!catalog_path || !model_id || !models_dir || !user_data_dir) {
        return SUZU_E_INVALID_ARGUMENT;
    }
    try {
        std::string err;
        SuzuStatus st = suzu::input::models::remove(catalog_path, model_id, models_dir, user_data_dir, &err);
        if (st != SUZU_OK && out_error_json && !err.empty()) {
            *out_error_json = suzu::input::json::dup(err);
        }
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_migration_preview_json(const char * source_dir,
                                                  const char * target_user_dir,
                                                  const char * target_models_dir,
                                                  char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!source_dir || !target_user_dir || !target_models_dir || !out_json) {
        return SUZU_E_INVALID_ARGUMENT;
    }
    try {
        std::string j;
        SuzuStatus st = suzu::input::migration::preview_json(
            source_dir, target_user_dir, target_models_dir, &j);
        if (st != SUZU_OK) return st;
        *out_json = suzu::input::json::dup(j);
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_migration_execute_json(const char * source_dir,
                                                  const char * target_user_dir,
                                                  const char * target_models_dir,
                                                  const char * staging_dir,
                                                  const char * options_json,
                                                  char ** out_result_json) {
    if (out_result_json) *out_result_json = nullptr;
    if (!source_dir || !target_user_dir || !target_models_dir || !staging_dir || !out_result_json) {
        return SUZU_E_INVALID_ARGUMENT;
    }
    try {
        std::string j;
        SuzuStatus st = suzu::input::migration::execute_json(
            source_dir, target_user_dir, target_models_dir, staging_dir,
            copy_str(options_json), &j);
        if (!j.empty()) {
            *out_result_json = suzu::input::json::dup(j);
        }
        return st;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_core_deleted_words_list_json(SuzuCore * core, const char * query,
                                                        int32_t offset, int32_t limit,
                                                        char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!core || !core->rime || !out_json) return SUZU_E_INVALID_ARGUMENT;
    try {
        return suzu::input::rime_core_deleted_words_list_json(core->rime.get(), query, offset, limit, out_json);
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" SuzuStatus suzu_core_deleted_word_restore_json(SuzuCore * core, const char * dict_name,
                                                          const char * raw_code, const char * text,
                                                          char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!core || !core->rime || !dict_name || !raw_code || !text) return SUZU_E_INVALID_ARGUMENT;
    try {
        return suzu::input::rime_core_deleted_word_restore_json(core->rime.get(), dict_name, raw_code, text, out_json);
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}
