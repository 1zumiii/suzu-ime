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
            const bool ok = std::strcmp(message_value, "success") == 0;
            if (ok || std::strcmp(message_value, "failure") == 0) {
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
            start_user_dicts_verify(st);
        } else if (std::strcmp(message_value, "failure") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_FAILED, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_FAILED;
            should_emit = true;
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

// 超时补刷的时限与次数：最后一键之后这么久内、每键至多刷新这么多次。时限过后用户可能已在看候选，不再换顺序
constexpr int64_t kRefreshWindowMs = 400;
constexpr int kRefreshMax = 3;

int64_t ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

// 按键之后登记（或清除）可刷新的组合。调用方已持有 rime_mu
void note_refreshable_locked(RimeCoreState * st, const SuzuSession * owner, bool composing) {
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (!composing) {
        st->refresh_owner = nullptr;
        return;
    }
    st->refresh_owner = owner;
    st->refresh_token = st->refresh_token >= 0x7fffffff ? 1 : st->refresh_token + 1;
    st->refresh_key_time = std::chrono::steady_clock::now();
    st->refresh_count = 0;
    st->refresh_posted = false;
}

// 按原输入重算候选。令牌过期、超出时限或次数、用户已操作候选（翻页、移动高亮、移动光标、部分选词）时不重算。
// 调用方已持有 rime_mu
bool refresh_candidates_locked(RimeCoreState * st, const SuzuSession * owner, RimeApi * api, RimeSessionId id,
                               int32_t token) {
    {
        std::lock_guard<std::mutex> lk(st->refresh_mu);
        if (!st->refresh_owner || st->refresh_owner != owner || token != st->refresh_token ||
            st->refresh_count >= kRefreshMax || ms_since(st->refresh_key_time) > kRefreshWindowMs)
            return false;
        st->refresh_count++;
        st->refresh_posted = false;
    }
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

void apply_app_options_locked(RimeCoreState * st, RimeApi * api, RimeSessionId id, const std::string & app_id);
void apply_secure_input_locked(RimeApi * api, RimeSessionState * ss, bool secure_input);

// 把全局中英文状态、按应用的选项和安全输入应用到会话（已持有 rime_mu）
void apply_session_options_locked(RimeCoreState * st, RimeSessionState * ss, RimeApi * api) {
    const RimeSessionId id = ss->rime_id;
    if (id == 0) return;
    if (st->has_global_ascii_mode) api->set_option(id, "ascii_mode", st->global_ascii_mode ? True : False);
    if (st->has_global_ascii_punct) api->set_option(id, "ascii_punct", st->global_ascii_punct ? True : False);
    apply_app_options_locked(st, api, id, ss->app_id);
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

// 配置文件在部署产物、用户目录或共享目录里是否存在。
// 文件不存在时 Rime 的 config_open 也读不到任何内容，却会每次写一条警告日志。
static bool rime_config_file_exists(const RimeCoreState * st, const char * config_id) {
    if (!st || !st->core) return true;  // 拿不到目录时照旧交给 Rime
    const std::string name = std::string(config_id) + ".yaml";
    std::error_code ec;
    for (const std::string * dir : {&st->core->user_data_dir, &st->core->shared_data_dir}) {
        if (dir->empty()) continue;
        const auto base = std::filesystem::u8path(*dir);
        if (std::filesystem::exists(base / "build" / name, ec) || std::filesystem::exists(base / name, ec)) {
            return true;
        }
    }
    return false;
}

// 读取 app_options/<app_id> 下的布尔选项并应用到 Rime 会话（先查 suzu 配置；macOS 再回退 squirrel）
void apply_app_options_locked(RimeCoreState * st, RimeApi * api, RimeSessionId id, const std::string & app_id) {
    if (id == 0 || app_id.empty()) return;
#if defined(_WIN32)
    const char * configs[] = {"suzu"};  // squirrel.yaml 是鼠须管的配置，Windows 上没有
#else
    const char * configs[] = {"suzu", "squirrel"};
#endif
    const std::string path = "app_options/" + app_id;
    for (const char * cid : configs) {
        if (!rime_config_file_exists(st, cid)) continue;
        RimeConfig cfg{};
        if (!api->config_open(cid, &cfg)) continue;
        RimeConfigIterator it{};
        bool applied = false;
        if (api->config_begin_map(&it, &cfg, path.c_str())) {
            while (api->config_next(&it)) {
                Bool v = False;
                if (it.key && it.path && api->config_get_bool(&cfg, it.path, &v)) {
                    api->set_option(id, it.key, v);
                    applied = true;
                }
            }
            api->config_end(&it);
        }
        api->config_close(&cfg);
        if (applied) break;
    }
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
        if (dicts_pending) start_user_dicts_verify(st.get());
    }

    out_state = std::move(st);
    return SUZU_OK;
}

void rime_core_shutdown(RimeCoreState * state) {
    if (!state) return;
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
        if (dicts_pending) start_user_dicts_verify(state);
    }
    return SUZU_OK;
}

SuzuDeployState rime_core_deploy_state(const RimeCoreState * state) {
    if (!state) return SUZU_DEPLOY_IDLE;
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
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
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
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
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
                                int32_t ctx_source, const std::string & ctx_text, int32_t command, int32_t arg,
                                SnapshotData & out_data) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/false);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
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

void rime_core_on_late_result(RimeCoreState * st) {
    if (!st || !st->core || !st->core->events) return;
    int32_t token = 0;
    {
        std::lock_guard<std::mutex> lk(st->refresh_mu);
        if (!st->refresh_owner || st->refresh_posted || st->refresh_count >= kRefreshMax ||
            ms_since(st->refresh_key_time) > kRefreshWindowMs)
            return;
        st->refresh_posted = true;
        token = st->refresh_token;
    }
    st->core->events->post(SUZU_EVENT_CANDIDATES_STALE, nullptr, std::to_string(token));
}

SnapshotData rime_session_snapshot(RimeCoreState * core_state, RimeSessionState * session_state) {
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    return capture_locked(session_state, rime(), id, /*handled=*/false);
}

SuzuStatus rime_session_set_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool value, SnapshotData & out_data) {
    if (!option || option[0] == '\0') return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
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
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    if (!api->select_schema(id, schema_id)) return SUZU_E_NOT_FOUND;
    out_data = capture_locked(session_state, api, id, /*handled=*/true);
    return SUZU_OK;
}

// ------------------------------------------------------------------ 用户词库误删词查询与恢复

#if defined(SUZU_NATIVE_PIPELINE)
namespace {

std::string ascii_lower_collapse_spaces(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    bool in_space = true;
    for (unsigned char c : s) {
        if (c <= ' ') {
            if (!in_space) {
                out.push_back(' ');
                in_space = true;
            }
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
            in_space = false;
        } else {
            out.push_back(static_cast<char>(c));
            in_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string ascii_lower_compact(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c <= ' ') continue;
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string trim_spaces(const std::string & s) {
    size_t a = 0;
    while (a < s.size() && static_cast<unsigned char>(s[a]) <= ' ') ++a;
    size_t b = s.size();
    while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') --b;
    return s.substr(a, b - a);
}

std::vector<std::string> discover_user_dicts(const std::string & user_data_dir) {
    std::vector<std::string> dicts;
    if (user_data_dir.empty()) return dicts;
    std::error_code ec;
    const auto root = std::filesystem::u8path(user_data_dir);
    if (!std::filesystem::is_directory(root, ec) || ec) return dicts;
    constexpr const char * kSuffix = ".userdb";
    constexpr size_t kSuffixLen = 7;
    for (const auto & entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) continue;
        const std::string fname = entry.path().filename().u8string();
        if (fname.size() <= kSuffixLen || fname[0] == '.') continue;
        if (fname.compare(fname.size() - kSuffixLen, kSuffixLen, kSuffix) != 0) continue;
        const std::string name = fname.substr(0, fname.size() - kSuffixLen);
        if (name.empty() || name[0] == '.') continue;
        dicts.push_back(name);
    }
    std::sort(dicts.begin(), dicts.end());
    dicts.erase(std::unique(dicts.begin(), dicts.end()), dicts.end());
    return dicts;
}

// 命中优先级：0=精确匹配，1=前缀匹配，2=子串匹配，-1=不匹配
int match_deleted_entry(const RimeCoreState::DeletedWordCacheItem & e,
                        const std::string & q_trim,
                        const std::string & q_lower,
                        const std::string & q_compact) {
    if (q_trim.empty()) return 0;

    const std::string text_lower = ascii_lower_collapse_spaces(e.text);
    const std::string code_lower = ascii_lower_collapse_spaces(e.code);
    const std::string code_compact = ascii_lower_compact(e.code);

    if (e.text == q_trim || text_lower == q_lower ||
        code_lower == q_lower || (!q_compact.empty() && code_compact == q_compact)) {
        return 0;
    }
    if (e.text.rfind(q_trim, 0) == 0 || text_lower.rfind(q_lower, 0) == 0 ||
        code_lower.rfind(q_lower, 0) == 0 ||
        (!q_compact.empty() && code_compact.rfind(q_compact, 0) == 0)) {
        return 1;
    }
    if (e.text.find(q_trim) != std::string::npos || text_lower.find(q_lower) != std::string::npos ||
        code_lower.find(q_lower) != std::string::npos ||
        (!q_compact.empty() && code_compact.find(q_compact) != std::string::npos)) {
        return 2;
    }
    return -1;
}

RimeCoreState::DeletedDictCache to_cache_entry(const native::DeletedDictScan & s) {
    RimeCoreState::DeletedDictCache c;
    c.dict = s.dict;
    c.tick = s.tick;
    c.readonly = s.readonly;
    c.readable = s.readable;
    c.entries.reserve(s.entries.size());
    for (const auto & e : s.entries) {
        c.entries.push_back({e.dict, e.code, e.raw_code, e.text});
    }
    return c;
}

}  // namespace

SuzuStatus rime_core_deleted_words_list_json(RimeCoreState * state, const char * query,
                                             int32_t offset, int32_t limit, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!state || !state->core || !out_json) return SUZU_E_INVALID_ARGUMENT;
    if (rime_core_is_maintaining(state)) return SUZU_E_NOT_READY;

    const int32_t safe_offset = offset < 0 ? 0 : offset;
    const int32_t safe_limit = limit <= 0 ? 200 : (limit > 1000 ? 1000 : limit);
    const std::string user_dir = state->core->user_data_dir;
    const std::vector<std::string> dict_names = discover_user_dicts(user_dir);

    // 1. 仅在词库 /tick 变化或首次扫描时扫盘，扫描按批持 rime_mu；搜索与翻页零扫描。
    // deleted_scan_mu 贯穿整个扫描，部署、同步和关闭前先等它，避免维护期间仍握着词库
    std::vector<RimeCoreState::DeletedDictCache> snapshots;
    snapshots.reserve(dict_names.size());
    {
        std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
        std::unordered_map<std::string, RimeCoreState::DeletedDictCache> prev_cache;
        {
            std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
            prev_cache = state->deleted_cache;
        }
        std::unordered_map<std::string, RimeCoreState::DeletedDictCache> next_cache;
        auto maintaining = [state] {
            RimeApi * api = rime();
            return state->deleted_scan_abort_refs.load(std::memory_order_acquire) > 0 ||
                   (api && api->is_maintenance_mode() != False);
        };
        for (const std::string & dict : dict_names) {
            native::UserDictPeek peek;
            {
                std::lock_guard<std::mutex> rlk(state->rime_mu);
                if (maintaining()) return SUZU_E_NOT_READY;
                native::release_idle_user_dict_handles(/*force=*/false);
                peek = native::peek_user_dict(user_dir, dict);
            }
            if (!peek.exists) continue;
            // 已加载的词库按 tick 判断是否变化；未加载的词库只有本进程的恢复、部署或同步会改它，
            // 这些路径都会清缓存，所以有缓存就直接用，不为查询重新打开 LevelDB
            auto it = prev_cache.find(dict);
            const bool reuse = it != prev_cache.end() && it->second.readable &&
                               (!peek.loaded || (it->second.tick == peek.tick && it->second.readonly == peek.readonly));
            if (reuse) {
                snapshots.push_back(it->second);
                next_cache[dict] = it->second;
                continue;
            }
            auto raw = native::scan_deleted_words_in_dict(user_dir, dict, state->rime_mu, maintaining);
            if (raw.aborted) return SUZU_E_NOT_READY;
            auto scanned = to_cache_entry(raw);
            snapshots.push_back(scanned);
            if (!scanned.tick.empty()) next_cache[dict] = std::move(scanned);
        }
        {
            std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
            state->deleted_cache = std::move(next_cache);
        }
    }

    // 1.5 合并 Ctrl+D 强制删词（suzu/cold_word_drop.tsv 中的 drop 行，不含 hide/reduce/pin）
    {
        constexpr const char * kColdDropDict = "强制删词";
        constexpr const char * kColdDropRawCode = "__cold_drop__";
        const auto dropped = suzu::addons::list_cold_dropped_words(user_dir);
        if (!dropped.empty()) {
            RimeCoreState::DeletedDictCache cold;
            cold.dict = kColdDropDict;
            cold.readonly = false;
            cold.readable = true;
            cold.entries.reserve(dropped.size());
            for (const std::string & word : dropped) {
                cold.entries.push_back({kColdDropDict, "全局屏蔽", kColdDropRawCode, word});
            }
            snapshots.push_back(std::move(cold));
        }
    }

    // 2. 在锁外完成搜索过滤、排序、分页和 JSON 序列化
    const std::string q_raw = query ? std::string(query) : std::string();
    const std::string q_trim = trim_spaces(q_raw);
    const std::string q_lower = ascii_lower_collapse_spaces(q_trim);
    const std::string q_compact = ascii_lower_compact(q_trim);

    struct RankedItem {
        int rank = 0;
        const RimeCoreState::DeletedWordCacheItem * entry = nullptr;
        bool readonly = false;
    };
    std::vector<RankedItem> matched;
    size_t all_total = 0;
    bool any_readonly = false;
    bool any_writable = false;

    for (const auto & s : snapshots) {
        if (s.readonly || !s.readable) any_readonly = true;
        else any_writable = true;
        all_total += s.entries.size();
        for (const auto & e : s.entries) {
            const int r = match_deleted_entry(e, q_trim, q_lower, q_compact);
            if (r >= 0) {
                matched.push_back({r, &e, s.readonly || !s.readable});
            }
        }
    }

    std::sort(matched.begin(), matched.end(), [](const RankedItem & a, const RankedItem & b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        if (a.entry->dict != b.entry->dict) return a.entry->dict < b.entry->dict;
        if (a.entry->code != b.entry->code) return a.entry->code < b.entry->code;
        return a.entry->text < b.entry->text;
    });

    const size_t total = matched.size();
    const size_t start = static_cast<size_t>(safe_offset) < total ? static_cast<size_t>(safe_offset) : total;
    const size_t end = std::min(total, start + static_cast<size_t>(safe_limit));
    const bool all_readonly = !snapshots.empty() && any_readonly && !any_writable;

    std::string out;
    out.reserve(256 + (end - start) * 96);
    out += "{\"entries\":[";
    for (size_t i = start; i < end; ++i) {
        if (i > start) out += ',';
        const auto & e = *matched[i].entry;
        out += "{\"dict\":";
        out += json::quote(e.dict);
        out += ",\"code\":";
        out += json::quote(e.code);
        out += ",\"raw_code\":";
        out += json::quote(e.raw_code);
        out += ",\"text\":";
        out += json::quote(e.text);
        out += ",\"readonly\":";
        out += matched[i].readonly ? "true" : "false";
        out += '}';
    }
    out += "],\"total\":";
    out += std::to_string(total);
    out += ",\"all_total\":";
    out += std::to_string(all_total);
    out += ",\"offset\":";
    out += std::to_string(safe_offset);
    out += ",\"limit\":";
    out += std::to_string(safe_limit);
    out += ",\"readonly\":";
    out += all_readonly ? "true" : "false";
    out += ",\"any_readonly\":";
    out += any_readonly ? "true" : "false";
    out += ",\"dicts\":[";
    for (size_t i = 0; i < snapshots.size(); ++i) {
        if (i > 0) out += ',';
        const auto & s = snapshots[i];
        out += "{\"name\":";
        out += json::quote(s.dict);
        out += ",\"readonly\":";
        out += (s.readonly || !s.readable) ? "true" : "false";
        out += ",\"readable\":";
        out += s.readable ? "true" : "false";
        out += ",\"deleted_count\":";
        out += std::to_string(s.entries.size());
        out += '}';
    }
    out += "]}";

    *out_json = json::dup(out);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState * state, const char * dict_name,
                                               const char * raw_code, const char * text, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!state || !state->core || !dict_name || dict_name[0] == '\0' ||
        !raw_code || raw_code[0] == '\0' || !text || text[0] == '\0') {
        return SUZU_E_INVALID_ARGUMENT;
    }

    // Ctrl+D 强制删词（suzu/cold_word_drop.tsv 的 drop 行）：直接从进程内共享存储移除并原子写盘，立即热生效
    if (std::strcmp(dict_name, "强制删词") == 0 && std::strcmp(raw_code, "__cold_drop__") == 0) {
        const auto cr = suzu::addons::restore_cold_dropped_word(state->core->user_data_dir, text);
        if (cr == suzu::addons::ColdDropRestoreStatus::IoError) {
            if (out_json) {
                *out_json = json::dup("{\"restored\":false,\"readonly\":false,\"error\":\"写入强制删词表失败，已保留原记录\"}");
            }
            return SUZU_E_IO;
        }
        if (out_json) {
            std::string j = "{\"restored\":true,\"already_restored\":";
            j += (cr == suzu::addons::ColdDropRestoreStatus::AlreadyRestored) ? "true" : "false";
            j += ",\"dict\":\"强制删词\",\"code\":\"全局屏蔽\",\"text\":";
            j += json::quote(text);
            j += '}';
            *out_json = json::dup(j);
            if (!*out_json) return SUZU_E_INTERNAL;
        }
        return SUZU_OK;
    }

    if (rime_core_is_maintaining(state)) return SUZU_E_NOT_READY;

    // 扫描发布快照与恢复失效必须串行，否则未加载的词库可能永久复用旧列表。
    std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
    native::RestoreWordResult r;
    {
        std::lock_guard<std::mutex> rlk(state->rime_mu);
        RimeApi * api = rime();
        if (api && api->is_maintenance_mode() != False) return SUZU_E_NOT_READY;
        native::release_idle_user_dict_handles(/*force=*/false);
        r = native::restore_deleted_word(state->core->user_data_dir, dict_name, raw_code, text);
    }

    // 使对应词库的扫描缓存失效，确保紧接着重查立刻反映最新状态
    {
        std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
        state->deleted_cache.erase(dict_name);
    }

    auto make_err = [&](bool readonly, const std::string & msg) {
        if (!out_json) return;
        std::string j = "{\"restored\":false,\"readonly\":";
        j += readonly ? "true" : "false";
        j += ",\"error\":";
        j += json::quote(msg);
        j += '}';
        *out_json = json::dup(j);
    };

    switch (r.code) {
        case native::RestoreWordResult::Code::Ok:
        case native::RestoreWordResult::Code::AlreadyRestored: {
            if (out_json) {
                std::string j = "{\"restored\":true,\"already_restored\":";
                j += (r.code == native::RestoreWordResult::Code::AlreadyRestored) ? "true" : "false";
                j += ",\"dict\":";
                j += json::quote(dict_name);
                j += ",\"code\":";
                j += json::quote(r.normalized_code);
                j += ",\"text\":";
                j += json::quote(text);
                j += '}';
                *out_json = json::dup(j);
                if (!*out_json) return SUZU_E_INTERNAL;
            }
            return SUZU_OK;
        }
        case native::RestoreWordResult::Code::NotFound:
            make_err(false, r.error.empty() ? "未找到该词条记录" : r.error);
            return SUZU_E_NOT_FOUND;
        case native::RestoreWordResult::Code::ReadOnly:
            make_err(true, r.error.empty() ? "用户词库为只读，无法恢复" : r.error);
            return SUZU_E_IO;
        case native::RestoreWordResult::Code::IoError:
        default:
            make_err(false, r.error.empty() ? "恢复词条失败" : r.error);
            return SUZU_E_IO;
    }
}
#else
SuzuStatus rime_core_deleted_words_list_json(RimeCoreState *, const char *, int32_t, int32_t, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState *, const char *, const char *, const char *,
                                               char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
#endif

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
                                int32_t, const std::string &, int32_t, int32_t, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SnapshotData rime_session_snapshot(RimeCoreState *, RimeSessionState *) { return SnapshotData{}; }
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
