#include "rime/rime_backend.h"

// json_lite.h 与 logic/shared.h 要在 rime_api.h 之前：rime_api.h 把 Bool 定义成宏
#include "util/json_lite.h"
#if defined(SUZU_HAS_AI)
#include "logic/shared.h"
#endif
#if defined(SUZU_NATIVE_PIPELINE)
#include "addons/cold_word_drop.h"
#include "native/rime_cxx.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "build_config.h"
#include "ai/ctxlink_host.h"
#include "platform/ctxlink.h"
#include "api/core_internal.h"
#include "rime/rime_state.h"
#if defined(SUZU_NATIVE_PIPELINE)
#include "hollow/backend.h"
#endif
#include "settings/settings.h"
#include "settings/grammar.h"
#include "dicts/user_dicts.h"
#include "suzu_core.h"

#if defined(SUZU_HAS_RIME)
#include "dicts/deploy.h"
#include "dicts/dict_pack.h"
#include <rime_api.h>
#endif

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"
#endif


namespace suzu::input {

// ------------------------------------------------------------------ UTF-8 -> UTF-16

int32_t utf8_byte_offset_to_utf16(const std::string & utf8, int byte_offset) {
    if (byte_offset <= 0 || utf8.empty()) return 0;
    const size_t limit =
        static_cast<size_t>(byte_offset) < utf8.size() ? static_cast<size_t>(byte_offset) : utf8.size();
    int32_t utf16 = 0;
    size_t i = 0;
    while (i < limit) {
        const unsigned char b = static_cast<unsigned char>(utf8[i]);
        if (b < 0x80) {
            i += 1;
            utf16 += 1;
        } else if ((b & 0xE0) == 0xC0) {
            i += (i + 2 <= utf8.size()) ? 2 : 1;
            utf16 += 1;
        } else if ((b & 0xF0) == 0xE0) {
            i += (i + 3 <= utf8.size()) ? 3 : 1;
            utf16 += 1;
        } else if ((b & 0xF8) == 0xF0) {
            if (i + 4 <= utf8.size()) {
                i += 4;
                utf16 += 2;  // 非 BMP 码点在 UTF-16 中占代理对（2 个码元）
            } else {
                i += 1;
                utf16 += 1;
            }
        } else {
            i += 1;
            utf16 += 1;
        }
    }
    return utf16;
}

int32_t rime_core_ai_state() {
#if defined(SUZU_HAS_AI)
    switch (suzu::shared_engine().state()) {
        case suzu::EngineState::Disabled: return SUZU_AI_DISABLED;
        case suzu::EngineState::Loading:  return SUZU_AI_LOADING;
        case suzu::EngineState::Ready:    return SUZU_AI_READY;
        case suzu::EngineState::Idle:
        case suzu::EngineState::Failed:
        default:                          return SUZU_AI_NO_MODEL;
    }
#else
    return SUZU_AI_DISABLED;
#endif
}

#if defined(SUZU_HAS_RIME)

namespace {

RimeApi * rime() { return rime_get_api(); }

std::mutex & global_setup_mu() {
    static std::mutex m;
    return m;
}

bool & global_rime_setup_done() {
    static bool done = false;
    return done;
}

constexpr const char * kRefreshOption = "_suzu_refresh";   // 超时补刷：只用来触发重算，不通知前端

// ------------------------------------------------------------------ 用户导入词库：部署后验证

constexpr const char * kUserDictSchema = "rime_ice";   // 合并词库挂在这个方案上（补丁链 suzu_dicts:/patch?）

void verify_user_dicts(RimeCoreState * st) {
    const std::string ud = st->core->user_data_dir;
    const dicts::VerifyResult r = dicts::verify_after_deploy(rime(), ud, kUserDictSchema, &st->rime_mu);
    if (r == dicts::VerifyResult::Committed) {
#if defined(SUZU_HAS_AI)
        suzu::shared_engine().refresh_lexicon();   // AI 候选生成随 active 一起切换
#endif
        return;
    }
    // 这里 dicts_busy 仍为真，prepare_user_dicts 不会替我们打开完整检查，所以显式传 true，并取走核心记下的标记
    if (r == dicts::VerifyResult::RolledBack) {
        dicts::consume_full_check(ud);
        rime_core_deploy(st, true);
    }
}

void start_user_dicts_verify(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->dicts_mu);
    if (st->dicts_busy.load()) return;
    dicts::Pending p;
    if (!dicts::read_pending(st->core->user_data_dir, &p)) return;
    if (st->dicts_thread.joinable()) st->dicts_thread.join();
    st->dicts_busy.store(true);
    st->dicts_thread = std::thread([st] {
        verify_user_dicts(st);
        st->dicts_busy.store(false);
    });
}

// 部署前：上次中途退出的先恢复；启用状态变了就装上新的一份（随后的部署里编译，部署完验证）
bool prepare_user_dicts(RimeCoreState * st) {
    if (st->dicts_busy.load()) return false;
    const std::string ud = st->core->user_data_dir;
    // 安装包换了内置主词库后，删掉不再更新的下载版本（删了要完整检查，词库要重新编译）
    const bool pack_reset = dict_pack::reconcile(ud, st->core->shared_data_dir);
    return dicts::prepare(ud) || pack_reset;
}

// 新引擎按部署好的配置重新准备
void rebuild_hollow(RimeCoreState * st) {
#if defined(SUZU_NATIVE_PIPELINE)
    if (st->hollow) hollow::rebuild(st);
#else
    (void)st;
#endif
}

void wait_hollow(RimeCoreState * st) {
#if defined(SUZU_NATIVE_PIPELINE)
    if (st->hollow) hollow::wait_ready(st);
#else
    (void)st;
#endif
}

void on_rime_notification(void * context_object, RimeSessionId session_id, const char * message_type,
                          const char * message_value) {
    auto * st = static_cast<RimeCoreState *>(context_object);
    if (!st || !st->core || !message_type) return;
    if (dicts::is_probe_session(session_id)) return;

    SuzuEventType ev_type{};
    bool should_emit = false;
    const char * detail = message_value;
    SuzuSession * session = nullptr;

    if (std::strcmp(message_type, "deploy") == 0 && message_value) {
        // librime 也用 deploy 通知词库同步。设备同步由协议回传结果，
        // 手动同步单独通知前端，两者都不触发方案部署验证和回滚。
        if (auto sync = std::atomic_load(&st->user_sync)) {
            bool ok = std::strcmp(message_value, "success") == 0;
            if (ok || std::strcmp(message_value, "failure") == 0) {
#if defined(SUZU_NATIVE_PIPELINE)
                if (ok && hollow::active(st)) ok = hollow::sync(st);   // librime 只同步旧词库，新引擎的用户词由它自己并入与写出
#endif
                sync->status.store(ok ? SUZU_OK : SUZU_E_IO);
                std::atomic_store(&st->user_sync, std::shared_ptr<UserSyncResult>{});
                if (sync->manual && st->core->events)
                    st->core->events->post(ok ? SUZU_EVENT_SYNC_SUCCEEDED : SUZU_EVENT_SYNC_FAILED, nullptr, {});
            }
            return;
        }
        if (std::strcmp(message_value, "start") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_STARTED;
            detail = nullptr;
            should_emit = true;
        } else if (std::strcmp(message_value, "success") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_SUCCEEDED;
            detail = nullptr;
            should_emit = true;
            rebuild_hollow(st);
            start_user_dicts_verify(st);
        } else if (std::strcmp(message_value, "failure") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_FAILED, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_FAILED;
            should_emit = true;
            rebuild_hollow(st);
            start_user_dicts_verify(st);   // 部署失败时验证也会失败，随即回滚到上一份
        }
    } else if (std::strcmp(message_type, "schema") == 0) {
        ev_type = SUZU_EVENT_SCHEMA_CHANGED;
        should_emit = true;
    } else if (std::strcmp(message_type, "option") == 0) {
        if (message_value && std::strstr(message_value, kRefreshOption)) return;   // 超时补刷触发的重算
        ev_type = SUZU_EVENT_OPTION_CHANGED;
        should_emit = true;
    }

    if (!should_emit) return;

    if (session_id != 0) {
        std::lock_guard<std::mutex> lock(st->sessions_mu);
        auto it = st->sessions.find(session_id);
        if (it != st->sessions.end()) session = it->second->owner;
    }

    if (st->core->events) {
        st->core->events->post(ev_type, session, detail ? std::string(detail) : std::string());
    }
}

// 按原输入重算候选。令牌过期、超出时限或次数、用户已操作候选（翻页、移动高亮、移动光标、部分选词）时不重算。
// 调用方已持有 rime_mu
bool refresh_candidates_locked(RimeCoreState * st, const SuzuSession * owner, RimeApi * api, RimeSessionId id,
                               int32_t token) {
    if (!claim_refresh_locked(st, owner, token)) return false;
    RIME_STRUCT(RimeContext, ctx);
    if (!api->get_context(id, &ctx)) return false;
    const bool untouched = ctx.composition.length > 0 && ctx.composition.sel_start == 0 && ctx.menu.page_no == 0 &&
                           ctx.menu.highlighted_candidate_index == 0;
    api->free_context(&ctx);
    if (!untouched) return false;
    const char * in = api->get_input(id);
    if (!in || !*in) return false;
    if (api->get_caret_pos(id) != std::strlen(in)) return false;
    // 输入不变时 set_input 会沿用已翻译的段落，不重算。切换一个内部选项：librime 收到选项变化后
    // 撤掉未确认的段落并重新翻译（RefreshNonConfirmedComposition），过滤器随之按原输入重跑，命中缓存
    api->set_option(id, kRefreshOption, !api->get_option(id, kRefreshOption));
    return true;
}

RimeTraits make_traits(const SuzuCore * core, const std::string & log_dir) {
    // 不加载 librime-lua：Suzu 的组件与方案工具都由原生管线实现。Windows 的 rime.dll 内置了 lua 模块，不列在这里就不会加载
    static const char * kModules[] = {"default", "deployer", "octagram", nullptr};
    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = core->shared_data_dir.c_str();
    traits.user_data_dir = core->user_data_dir.c_str();
    traits.app_name = core->app_name.empty() ? "rime.suzu" : core->app_name.c_str();
    traits.distribution_name = core->distribution_name.empty() ? "Suzu" : core->distribution_name.c_str();
    traits.distribution_code_name =
        core->distribution_code_name.empty() ? "Suzu" : core->distribution_code_name.c_str();
    traits.distribution_version =
        core->distribution_version.empty() ? SUZU_CORE_VERSION_STRING : core->distribution_version.c_str();
    if (RimeApi * api = rime(); api && RIME_API_AVAILABLE(api, find_module) && api->find_module("octagram") != nullptr) {
        traits.modules = kModules;
    }
    traits.min_log_level = 1;  // WARNING
    traits.log_dir = log_dir.c_str();
    return traits;
}

void register_session_mapping(RimeCoreState * st, RimeSessionId id, RimeSessionState * ss) {
    if (id == 0) return;
    std::lock_guard<std::mutex> lock(st->sessions_mu);
    st->sessions[id] = ss;
}

void unregister_session_mapping(RimeCoreState * st, RimeSessionId id) {
    if (id == 0) return;
    std::lock_guard<std::mutex> lock(st->sessions_mu);
    st->sessions.erase(id);
}

void apply_secure_input_locked(RimeApi * api, RimeSessionState * ss, bool secure_input);

// 把全局中英文状态、按应用的选项和安全输入应用到会话（已持有 rime_mu）
void apply_session_options_locked(RimeCoreState * st, RimeSessionState * ss, RimeApi * api) {
    const RimeSessionId id = ss->rime_id;
    if (id == 0) return;
    if (st->has_global_ascii_mode) api->set_option(id, "ascii_mode", st->global_ascii_mode ? True : False);
    if (st->has_global_ascii_punct) api->set_option(id, "ascii_punct", st->global_ascii_punct ? True : False);
    for (const auto & [name, on] : read_app_options(st, api, ss->app_id)) api->set_option(id, name.c_str(), on ? True : False);
    apply_secure_input_locked(api, ss, ss->secure_input);
}

// 在已持有 st->rime_mu 时调用：确保会话拥有有效的 RimeSessionId。
// 部署和同步会清掉全部 Rime 会话，这里按需重建，并补回宿主相关的选项。
RimeSessionId ensure_session_locked(RimeCoreState * st, RimeSessionState * ss) {
    RimeApi * api = rime();
    if (!api) return 0;
    if (api->is_maintenance_mode()) return 0;
    if (ss->rime_id != 0 && api->find_session(ss->rime_id)) {
        return ss->rime_id;
    }
    const bool recreated = ss->restore_options || ss->rime_id != 0 || !ss->app_id.empty();
    if (ss->rime_id != 0) {
        unregister_session_mapping(st, ss->rime_id);
        ss->rime_id = 0;
    }
    // 旧会话保存的 AI 开关已随会话失效，新会话从方案默认值开始
    ss->secure_saved_ai_valid = false;
    RimeSessionId id = api->create_session();
    if (id != 0) {
        ss->rime_id = id;
        register_session_mapping(st, id, ss);
        if (recreated) apply_session_options_locked(st, ss, api);
        ss->restore_options = false;
    }
    return id;
}

void apply_secure_input_locked(RimeApi * api, RimeSessionState * ss, bool secure_input) {
    if (!ss || ss->rime_id == 0) return;
    if (secure_input) {
        if (!ss->secure_saved_ai_valid) {
            ss->secure_saved_ai_rerank = api->get_option(ss->rime_id, "ai_rerank") != False;
            ss->secure_saved_no_log = api->get_option(ss->rime_id, "ai_no_log") != False;
            ss->secure_saved_ai_valid = true;
        }
        api->set_option(ss->rime_id, "ai_no_log", True);
        api->set_option(ss->rime_id, "ai_rerank", False);
    } else if (ss->secure_saved_ai_valid) {
        api->set_option(ss->rime_id, "ai_no_log", ss->secure_saved_no_log ? True : False);
        api->set_option(ss->rime_id, "ai_rerank", ss->secure_saved_ai_rerank ? True : False);
        ss->secure_saved_ai_valid = false;
    }
}

// 从 Rime 会话抽取当前完整快照（已持有 rime_mu）
SnapshotData capture_snapshot_locked(RimeApi * api, RimeSessionId id, bool handled) {
    SnapshotData d;
    d.handled = handled;
    d.ai_state = rime_core_ai_state();
    if (!api || id == 0) return d;

    if (RIME_API_AVAILABLE(api, get_input)) {
        if (const char * input = api->get_input(id); input && *input) d.raw_input = input;
    }

    RIME_STRUCT(RimeCommit, commit);
    if (api->get_commit(id, &commit)) {
        if (commit.text && commit.text[0] != '\0') {
            d.commit_text = std::string(commit.text);
        }
        api->free_commit(&commit);
    }

    RIME_STRUCT(RimeContext, ctx);
    if (api->get_context(id, &ctx)) {
        if (ctx.composition.preedit) {
            d.preedit = ctx.composition.preedit;
            d.preedit_caret = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.cursor_pos);
            d.preedit_sel_start = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.sel_start);
            d.preedit_sel_end = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.sel_end);
        }
        if (ctx.commit_text_preview && ctx.commit_text_preview[0] != '\0') {
            d.commit_preview = std::string(ctx.commit_text_preview);
        }

        const auto & menu = ctx.menu;
        d.page_size = menu.page_size > 0 ? static_cast<uint32_t>(menu.page_size) : 0;
        d.page_no = menu.page_no >= 0 ? static_cast<uint32_t>(menu.page_no) : 0;
        d.is_last_page = menu.is_last_page != False;

        const size_t select_keys_len = menu.select_keys ? std::strlen(menu.select_keys) : 0;
        if (menu.num_candidates > 0 && menu.candidates) {
            d.candidates.reserve(static_cast<size_t>(menu.num_candidates));
            for (int i = 0; i < menu.num_candidates; ++i) {
                CandidateData c;
                c.text = menu.candidates[i].text ? menu.candidates[i].text : "";
                if (menu.candidates[i].comment && menu.candidates[i].comment[0] != '\0') {
                    c.comment = std::string(menu.candidates[i].comment);
                }
                if (ctx.select_labels && ctx.select_labels[i] && ctx.select_labels[i][0] != '\0') {
                    c.label = std::string(ctx.select_labels[i]);
                } else if (static_cast<size_t>(i) < select_keys_len) {
                    c.label = std::string(1, menu.select_keys[i]);
                } else {
                    c.label = std::to_string((i + 1) % 10);
                }
                d.candidates.push_back(std::move(c));
            }
            d.highlighted = menu.highlighted_candidate_index;
        } else {
            d.highlighted = -1;
        }
        api->free_context(&ctx);
    }

    RIME_STRUCT(RimeStatus, st);
    if (api->get_status(id, &st)) {
        if (st.schema_id) d.schema_id = st.schema_id;
        if (st.schema_name) d.schema_name = st.schema_name;
        d.composing = st.is_composing != False;
        d.ascii_mode = st.is_ascii_mode != False;
        d.full_shape = st.is_full_shape != False;
        d.simplified = st.is_simplified != False;
        d.ascii_punct = st.is_ascii_punct != False;
        api->free_status(&st);
    }

    return d;
}

#if defined(SUZU_NATIVE_PIPELINE)
// 本会话的原生管线（已持有 rime_mu）。Rime 会话重建或换了方案时重新创建
native::NativeSession * native_for_locked(RimeSessionState * ss, RimeApi * api, RimeSessionId id) {
    if (!api || id == 0) return nullptr;
    char schema[128] = {0};
    if (!api->get_current_schema(id, schema, sizeof schema)) schema[0] = 0;
    const bool stale = !ss->native_checked || ss->native_schema != schema ||
                       (ss->native && ss->native->rime_id() != static_cast<uintptr_t>(id));
    if (stale) {
        ss->native.reset();
        ss->native = native::NativeSession::create(static_cast<uintptr_t>(id));
        ss->native_schema = schema;
        ss->native_checked = true;
    }
    return ss->native.get();
}

// Rime 处理完以后取快照：原生管线先按需重跑，再用 Suzu 的列表覆盖候选（已持有 rime_mu）
SnapshotData capture_locked(RimeSessionState * ss, RimeApi * api, RimeSessionId id, bool handled) {
    native::NativeSession * n = native_for_locked(ss, api, id);
    if (n) n->after_rime();
    SnapshotData d = capture_snapshot_locked(api, id, handled);
    if (n) n->fill_snapshot(d);
    return d;
}
#else
SnapshotData capture_locked(RimeSessionState *, RimeApi * api, RimeSessionId id, bool handled) {
    return capture_snapshot_locked(api, id, handled);
}
#endif

}  // namespace

SuzuStatus rime_core_init(SuzuCore * core, RimeCoreStatePtr & out_state) {
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    RimeCoreStatePtr st(new RimeCoreState());
    st->core = core;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::wanted(core->user_data_dir)) st->hollow = hollow::create();
#endif

    std::error_code ec;
    const auto user_dir = std::filesystem::u8path(core->user_data_dir);
    const auto log_dir = core->log_dir.empty()
        ? user_dir / "logs"
        : std::filesystem::u8path(core->log_dir);
    std::filesystem::create_directories(user_dir, ec);
    std::filesystem::create_directories(log_dir, ec);
    st->resolved_log_dir = log_dir.u8string();

    RimeTraits traits = make_traits(core, st->resolved_log_dir);
    {
        std::lock_guard<std::mutex> lock(global_setup_mu());
        if (!global_rime_setup_done()) {
            api->setup(&traits);
            global_rime_setup_done() = true;
        }
    }

    api->set_notification_handler(&on_rime_notification, st.get());
    api->initialize(&traits);
#if defined(SUZU_NATIVE_PIPELINE)
    native::register_rime_components();   // 过渡期的原生 Rime 组件，必须在创建会话之前
#endif

    // 后台部署检查，不等待完成；先初始化 deployer 再调度 suzu.yaml（与鼠须管部署 squirrel.yaml 同理）
    st->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
    if (RIME_API_AVAILABLE(api, deployer_initialize)) {
        api->deployer_initialize(&traits);
    }
    if (RIME_API_AVAILABLE(api, deploy_config_file)) {
        api->deploy_config_file("suzu.yaml", "config_version");
    }
    // 删掉旧版设置页加在 rime_ice.custom.yaml 里的接入行后要完整部署，否则旧编译产物继续缺默认项
    const bool migrated = settings::migrate(core->user_data_dir);
    // 没装语法模型时写入停用补丁，免得每个会话都去加载不存在的 .gram（issue #8）
    const bool grammar_changed = settings::sync_grammar_patch(core->user_data_dir, core->shared_data_dir);
    const bool dicts_pending = prepare_user_dicts(st.get());
    // 装了新的合并词库就做完整检查：librime 按秒比较修改时间，同一秒内写的补丁可能检测不到
    if (!api->start_maintenance((migrated || grammar_changed || dicts_pending) ? True : False)) {
        st->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
        rebuild_hollow(st.get());
        if (dicts_pending) start_user_dicts_verify(st.get());
    }

    out_state = std::move(st);
    return SUZU_OK;
}

void rime_core_shutdown(RimeCoreState * state) {
    if (!state) return;
#if defined(SUZU_NATIVE_PIPELINE)
    if (state->hollow) hollow::shutdown(state);
#endif
    RimeApi * api = rime();
    {
        std::lock_guard<std::mutex> lk(state->dicts_mu);
        if (state->dicts_thread.joinable()) state->dicts_thread.join();
    }
    if (api) {
        api->join_maintenance_thread();
        struct AbortScanGuard {
        std::atomic<int> & refs;
        explicit AbortScanGuard(std::atomic<int> & r) : refs(r) { refs.fetch_add(1, std::memory_order_release); }
        ~AbortScanGuard() { refs.fetch_sub(1, std::memory_order_release); }
    } abort_scan(state->deleted_scan_abort_refs);
    std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
        std::lock_guard<std::mutex> lock(state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
        native::release_idle_user_dict_handles(/*force=*/true);
#endif
        api->set_notification_handler(nullptr, nullptr);
        cleanup_sessions_locked(state, api);
        api->finalize();
    }
    {
        std::lock_guard<std::mutex> lock(state->sessions_mu);
        state->sessions.clear();
    }
}

SuzuStatus rime_core_deploy(RimeCoreState * state, bool full_check) {
    if (!state) return SUZU_E_INVALID_ARGUMENT;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    struct AbortScanGuard {
        std::atomic<int> & refs;
        explicit AbortScanGuard(std::atomic<int> & r) : refs(r) { refs.fetch_add(1, std::memory_order_release); }
        ~AbortScanGuard() { refs.fetch_sub(1, std::memory_order_release); }
    } abort_scan(state->deleted_scan_abort_refs);
    std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) {
        return SUZU_E_NOT_READY;
    }
    // 上一次维护若异常退出、没有发结束通知，不能把本次部署认成同步。
    std::atomic_store(&state->user_sync, std::shared_ptr<UserSyncResult>{});
    state->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
    release_deleted_words_state_locked(state);
    // 部署会关闭各会话共用的词典文件，留下的会话只剩用户词库可查（鼠须管、小狼毫同样在部署前清掉会话）。
    // 会话在下次按键时由 ensure_session_locked 重建。
    cleanup_sessions_locked(state, api);
    if (RIME_API_AVAILABLE(api, deploy_config_file)) {
        api->deploy_config_file("suzu.yaml", "config_version");
    }
    // 设置页下载或导入语法模型后会触发部署：这里删掉自动写的停用补丁（issue #8）
    const bool grammar_changed = state->core &&
        settings::sync_grammar_patch(state->core->user_data_dir, state->core->shared_data_dir);
    const bool dicts_pending = prepare_user_dicts(state);
    if (!api->start_maintenance((full_check || grammar_changed || dicts_pending) ? True : False)) {
        state->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
        rebuild_hollow(state);
        if (dicts_pending) start_user_dicts_verify(state);
    }
    return SUZU_OK;
}

SuzuDeployState rime_core_deploy_state(const RimeCoreState * state) {
    if (!state) return SUZU_DEPLOY_IDLE;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::preparing(state)) return SUZU_DEPLOY_RUNNING;
#endif
    return static_cast<SuzuDeployState>(state->deploy_state.load(std::memory_order_acquire));
}

SuzuStatus rime_core_config_get_json(RimeCoreState * state, const char * config_id, const char * key,
                                     char ** out_json) {
    if (!state || !config_id || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
#if defined(SUZU_HAS_AI)
    if (key && *key && state->core && !state->core->user_data_dir.empty() &&
        std::strcmp(config_id, "rime_ice.schema") == 0) {
        if (auto over = suzu::logic::shared().overrides.get_json(state->core->user_data_dir, key)) {
            *out_json = json::dup(*over);
            return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
        }
    }
#endif
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeConfig cfg{};
    if (!api->config_open(config_id, &cfg)) {
        return SUZU_E_NOT_FOUND;
    }
    std::string json;
    const bool ok = serialize_config_node(api, &cfg, key, json, 0);
    api->config_close(&cfg);
    if (!ok) return SUZU_E_NOT_FOUND;

    *out_json = json::dup(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_schema_list_json(RimeCoreState * state, char ** out_json) {
    if (!state || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeSchemaList list{};
    if (!api->get_schema_list(&list)) {
        *out_json = json::dup("[]");
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    }
    std::string json = "[";
    for (size_t i = 0; i < list.size; ++i) {
        if (i > 0) json.push_back(',');
        json += "{\"id\":";
        json += json::quote(list.list[i].schema_id ? list.list[i].schema_id : "");
        json += ",\"name\":";
        json += json::quote(list.list[i].name ? list.list[i].name : "");
        json.push_back('}');
    }
    json.push_back(']');
    api->free_schema_list(&list);

    *out_json = json::dup(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

RimeSessionStatePtr rime_session_create(RimeCoreState * core_state, SuzuSession * owner) {
    RimeSessionStatePtr ss(new RimeSessionState());
    ss->owner = owner;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return ss;   // 激活或按键时再建
#endif
    if (core_state) {
        std::lock_guard<std::mutex> lock(core_state->rime_mu);
        (void)ensure_session_locked(core_state, ss.get());
    }
    return ss;
}

void rime_session_destroy(RimeCoreState * core_state, RimeSessionState * session_state) {
    if (!core_state || !session_state) return;
    ctxlink_unbind_session(session_state->owner);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (core_state->hollow) hollow::destroy_session(core_state, session_state);
#endif
    {
        std::lock_guard<std::mutex> lk(core_state->refresh_mu);
        if (core_state->refresh_owner == session_state->owner) core_state->refresh_owner = nullptr;
    }
    if (session_state->rime_id != 0) {
#if defined(SUZU_NATIVE_PIPELINE)
        session_state->native.reset();
#endif
        RimeApi * api = rime();
        if (api && api->find_session(session_state->rime_id)) {
            api->destroy_session(session_state->rime_id);
        }
        unregister_session_mapping(core_state, session_state->rime_id);
        session_state->rime_id = 0;
    }
}

SnapshotData rime_session_activate(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                   int32_t ctx_source, const std::string & ctx_text) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/true);
    wait_hollow(core_state);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::activate(core_state, session_state, {owner, app_id, secure_input});
#endif
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    note_refreshable_locked(core_state, owner, false);
    if (id != 0 && api) apply_session_options_locked(core_state, session_state, api);
    return capture_locked(session_state, api, id, /*handled=*/false);
}

SnapshotData rime_session_deactivate(RimeCoreState * core_state, RimeSessionState * session_state,
                                     const SuzuSession * owner) {
    ctxlink_unbind_session(owner);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::deactivate(core_state, session_state, owner);
#endif
    note_refreshable_locked(core_state, owner, false);
    RimeApi * api = rime();
    if (!api || session_state->rime_id == 0 || !api->find_session(session_state->rime_id)) {
        SnapshotData d;
        d.ai_state = rime_core_ai_state();
        return d;
    }
    api->commit_composition(session_state->rime_id);
    return capture_locked(session_state, api, session_state->rime_id, /*handled=*/false);
}

SnapshotData rime_session_process_key(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                      int32_t ctx_source, const std::string & ctx_text, int32_t keycode,
                                      int32_t modifiers) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/false);
    wait_hollow(core_state);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::process_key(core_state, session_state, {owner, app_id, secure_input}, keycode, modifiers);
#endif
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) {
        SnapshotData d;
        d.handled = false;
        d.ai_state = rime_core_ai_state();
        return d;
    }
#if defined(SUZU_NATIVE_PIPELINE)
    bool handled = false;
    if (native::NativeSession * n = native_for_locked(session_state, api, id)) {
        n->after_rime();   // 会话刚建或上次之后 Rime 有变化时先对齐列表，拦截的键要按它选
        const std::optional<bool> pre = n->before_key(keycode, modifiers);
        handled = pre ? *pre : api->process_key(id, keycode, modifiers) != False;
    } else {
        handled = api->process_key(id, keycode, modifiers) != False;
    }
    native::release_idle_user_dict_handles(/*force=*/false);
#else
    const bool handled = api->process_key(id, keycode, modifiers) != False;
#endif
    core_state->global_ascii_mode = api->get_option(id, "ascii_mode") != False;
    core_state->has_global_ascii_mode = true;
    core_state->global_ascii_punct = api->get_option(id, "ascii_punct") != False;
    core_state->has_global_ascii_punct = true;
    // 在生成候选前登记，避免快速完成的异步任务把通知发给上一键。释放键保留原令牌。
    if (!(modifiers & (1 << 30))) {
        const bool editing = (keycode >= 'a' && keycode <= 'z') || keycode == '\'' || keycode == 0xff08;
        note_refreshable_locked(core_state, owner, editing && handled && !secure_input);
    }
    SnapshotData snap = capture_locked(session_state, api, id, handled);
    if (!snap.composing || snap.preedit.empty()) note_refreshable_locked(core_state, owner, false);
    diag_after_key_locked(core_state, session_state, api, id, keycode, modifiers, handled, snap);
    return snap;
}

SuzuStatus rime_session_command(RimeCoreState * core_state, RimeSessionState * session_state,
                                const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                int32_t ctx_source, const std::string & ctx_text, int32_t command,
                                const uint64_t * page_token, int32_t arg, SnapshotData & out_data) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/false);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::command(core_state, session_state, {owner, app_id, secure_input}, command, page_token, arg, out_data);
#else
    (void)page_token;
#endif
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) {
        return SUZU_E_NOT_READY;
    }

    if (command == SUZU_CMD_HOST_EDIT) {
        const int32_t kind = arg & 0xFF;
        const int32_t count = (arg >> 8) + 1;
        if (arg < 0 || kind < SUZU_HOST_EDIT_BACKSPACE || kind > SUZU_HOST_EDIT_OTHER || count > SUZU_HOST_EDIT_MAX_REPEAT)
            return SUZU_E_INVALID_ARGUMENT;
    }
    if (command != SUZU_CMD_REFRESH)
        note_refreshable_locked(core_state, owner, false);   // 用户操作了候选：不再补刷
    bool ok = false;
#if defined(SUZU_NATIVE_PIPELINE)
    if (native::NativeSession * n = native_for_locked(session_state, api, id)) {
        n->after_rime();
        bool done = true;
        switch (command) {
            case SUZU_CMD_REFRESH:
                ok = n->untouched() && refresh_candidates_locked(core_state, owner, api, id, arg);
                break;
            case SUZU_CMD_SELECT:
                if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
                ok = n->select_on_page(static_cast<size_t>(arg));
                break;
            case SUZU_CMD_HIGHLIGHT:
                if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
                ok = n->highlight_on_page(static_cast<size_t>(arg));
                break;
            case SUZU_CMD_FORGET:
                if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
                ok = n->forget_on_page(static_cast<size_t>(arg));
                break;
            case SUZU_CMD_PAGE_UP:
                ok = n->change_page(true);
                break;
            case SUZU_CMD_PAGE_DOWN:
                ok = n->change_page(false);
                break;
            case SUZU_CMD_HOST_EDIT:
                n->host_edit(arg & 0xFF, (arg >> 8) + 1);
                ok = true;
                break;
            default:
                done = false;
                break;
        }
        if (done) {
            out_data = capture_locked(session_state, api, id, ok);
            return SUZU_OK;
        }
    }
#endif
    switch (command) {
        case SUZU_CMD_REFRESH:
            ok = refresh_candidates_locked(core_state, owner, api, id, arg);
            break;
        case SUZU_CMD_SELECT:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            ok = api->select_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            break;
        case SUZU_CMD_HIGHLIGHT:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            if (RIME_API_AVAILABLE(api, highlight_candidate_on_current_page)) {
                ok = api->highlight_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            }
            break;
        case SUZU_CMD_FORGET:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            if (RIME_API_AVAILABLE(api, delete_candidate_on_current_page)) {
                ok = api->delete_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            }
            break;
        case SUZU_CMD_PAGE_UP:
            if (RIME_API_AVAILABLE(api, change_page)) {
                ok = api->change_page(id, True) != False;
            }
            break;
        case SUZU_CMD_PAGE_DOWN:
            if (RIME_API_AVAILABLE(api, change_page)) {
                ok = api->change_page(id, False) != False;
            }
            break;
        case SUZU_CMD_COMMIT_COMPOSITION:
            ok = api->commit_composition(id) != False;
            break;
        case SUZU_CMD_CLEAR_COMPOSITION:
            api->clear_composition(id);
            ok = true;
            break;
        case SUZU_CMD_SET_CARET:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            api->set_caret_pos(id, static_cast<size_t>(arg));
            ok = true;
            break;
        case SUZU_CMD_HOST_EDIT:   // 没有业务层时只让宿主快照作废
            ctxlink::edit_reset();
            ok = true;
            break;
        default:
            return SUZU_E_INVALID_ARGUMENT;
    }

    out_data = capture_locked(session_state, api, id, ok);
    return SUZU_OK;
}

SuzuStatus rime_session_commit_result(RimeCoreState * core_state, RimeSessionState * session_state, uint64_t commit_id, bool ok) {
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::commit_result(session_state, commit_id, ok);
#endif
    (void)session_state, (void)commit_id, (void)ok;   // 旧引擎上屏时就已学习
    return SUZU_OK;
}

std::string rime_core_status_fields(RimeCoreState * state) {
#if defined(SUZU_NATIVE_PIPELINE)
    if (state && state->hollow) return hollow::status_fields(state);
#endif
    (void)state;
    return "\"engine\":\"rime\"";
}

SnapshotData rime_session_snapshot(RimeCoreState * core_state, RimeSessionState * session_state) {
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::snapshot(core_state, session_state);
#endif
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    return capture_locked(session_state, rime(), id, /*handled=*/false);
}

SuzuStatus rime_session_set_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool value, SnapshotData & out_data) {
    if (!option || option[0] == '\0') return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::set_option(core_state, session_state, option, value, out_data);
#endif
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    note_refreshable_locked(core_state, session_state->owner, false);
    if (session_state->secure_input) {
        if (std::strcmp(option, "ai_no_log") == 0) value = true;
        if (std::strcmp(option, "ai_rerank") == 0) value = false;
    }
    api->set_option(id, option, value ? True : False);
    if (std::strcmp(option, "ascii_mode") == 0) {
        core_state->global_ascii_mode = value;
        core_state->has_global_ascii_mode = true;
    } else if (std::strcmp(option, "ascii_punct") == 0) {
        core_state->global_ascii_punct = value;
        core_state->has_global_ascii_punct = true;
    }
    out_data = capture_locked(session_state, api, id, /*handled=*/true);
    return SUZU_OK;
}

SuzuStatus rime_session_get_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool * out_value) {
    if (!option || option[0] == '\0' || !out_value) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::get_option(core_state, session_state, option, out_value);
#endif
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    *out_value = api->get_option(id, option) != False;
    return SUZU_OK;
}

SuzuStatus rime_session_select_schema(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const char * schema_id, SnapshotData & out_data) {
    if (!schema_id || schema_id[0] == '\0') return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(core_state)) return hollow::select_schema(core_state, session_state, schema_id, out_data);
#endif
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    if (!api->select_schema(id, schema_id)) return SUZU_E_NOT_FOUND;
    out_data = capture_locked(session_state, api, id, /*handled=*/true);
    return SUZU_OK;
}

#else  // !SUZU_HAS_RIME

struct RimeCoreState {};
struct RimeSessionState {};

SuzuStatus rime_core_init(SuzuCore *, RimeCoreStatePtr & out_state) {
    out_state.reset(new RimeCoreState());
    return SUZU_OK;
}
void rime_core_shutdown(RimeCoreState *) {}
void rime_core_on_late_result(RimeCoreState *) {}
SuzuStatus rime_core_deploy(RimeCoreState *, bool) { return SUZU_E_NOT_IMPLEMENTED; }
SuzuDeployState rime_core_deploy_state(const RimeCoreState *) { return SUZU_DEPLOY_IDLE; }
SuzuStatus rime_core_sync_user_data(RimeCoreState *, std::shared_ptr<UserSyncResult>) { return SUZU_E_NOT_IMPLEMENTED; }
bool rime_core_is_maintaining(RimeCoreState *) { return false; }
SuzuStatus rime_core_config_get_json(RimeCoreState *, const char *, const char *, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_schema_list_json(RimeCoreState *, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_deleted_words_list_json(RimeCoreState *, const char *, int32_t, int32_t, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState *, const char *, const char *, const char *,
                                               char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
RimeSessionStatePtr rime_session_create(RimeCoreState *, SuzuSession *) {
    return RimeSessionStatePtr(new RimeSessionState());
}
void rime_session_destroy(RimeCoreState *, RimeSessionState *) {}
SnapshotData rime_session_activate(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &, bool,
                                   int32_t, const std::string &) {
    return SnapshotData{};
}
SnapshotData rime_session_deactivate(RimeCoreState *, RimeSessionState *, const SuzuSession *) { return SnapshotData{}; }
SnapshotData rime_session_process_key(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &,
                                      bool, int32_t, const std::string &, int32_t, int32_t) {
    return SnapshotData{};
}
SuzuStatus rime_session_command(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &, bool,
                                int32_t, const std::string &, int32_t, const uint64_t *, int32_t, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SnapshotData rime_session_snapshot(RimeCoreState *, RimeSessionState *) { return SnapshotData{}; }
SuzuStatus rime_session_commit_result(RimeCoreState *, RimeSessionState *, uint64_t, bool) { return SUZU_OK; }
std::string rime_core_status_fields(RimeCoreState *) { return "\"engine\":\"none\""; }
SuzuStatus rime_session_set_option(RimeCoreState *, RimeSessionState *, const char *, bool, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_session_get_option(RimeCoreState *, RimeSessionState *, const char *, bool *) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_session_select_schema(RimeCoreState *, RimeSessionState *, const char *, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}

#endif  // SUZU_HAS_RIME

void RimeCoreStateDeleter::operator()(RimeCoreState * p) const { delete p; }
void RimeSessionStateDeleter::operator()(RimeSessionState * p) const { delete p; }

}  // namespace suzu::input
