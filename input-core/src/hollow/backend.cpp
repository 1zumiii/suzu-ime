#include "hollow/backend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>

#include "hollow/engine.h"
#include "hollow/rime_bridge.h"
#include "native/ai_link.h"
#include "native/global_state.h"
#include "native/session.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"
// 下面两个会带进 rime_api.h，它把 Bool 定义成宏，要放在业务层头文件之后
#include "api/core_internal.h"
#include "rime/rime_state.h"

namespace suzu::input::hollow {

struct Backend {
    std::shared_ptr<Engine> engine;
    std::shared_ptr<const Assets> ready;        // 准备好、还没换上的
    std::vector<RimeSessionState *> sessions;   // 引擎换掉时要放下的会话
    std::string error;                          // 最近一次准备失败的原因
    std::string live;                           // 最近一次准备时的设置（hollow::live_settings）
    std::atomic<bool> up{false}, fallback{false};   // 换上过引擎；第一次准备失败，暂由旧引擎处理
    std::condition_variable first;              // up 或 fallback 变了。配 worker_mu

    std::mutex worker_mu;
    std::thread worker;
    std::atomic<bool> again{false}, busy{false}, stopping{false};
};

namespace {

bool composing(const Backend & b) {
    return std::any_of(b.sessions.begin(), b.sessions.end(), [](const RimeSessionState * s) { return s->hollow && s->hollow->composing(); });
}

// 有准备好的新资源、又没有会话在组字：换上。旧引擎先整个放下，用户词文件不会同时有两个写入者
void adopt_locked(RimeCoreState * st) {
    Backend & b = *st->hollow;
    if (!b.ready || composing(b)) return;
    for (RimeSessionState * s : b.sessions) {
        s->hollow.reset();
        s->secure_saved_ai_valid = false;
    }
    b.engine.reset();
    native::native_global_init(st->core->user_data_dir);
    static std::string last_dir;                // 词对记录在进程内只有一份：换了用户目录要重新读
    if (!last_dir.empty() && last_dir != st->core->user_data_dir) logic::shared().pairs.reset_all();
    last_dir = st->core->user_data_dir;
    b.engine = std::make_shared<Engine>(std::exchange(b.ready, nullptr), native::global_state(), &native::ai_backend());
    b.fallback = false;
    b.up = true;
}

void prepare(RimeCoreState * st) {
    Backend & b = *st->hollow;
    RimeApi * api = rime_get_api();
    // 部署成功的通知在维护线程里发出，等它收尾
    for (int i = 0; i < 6000 && !b.stopping && api->is_maintenance_mode(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (b.stopping) return;
    std::string id;
    std::optional<std::string> flat;
    {
        std::lock_guard<std::mutex> lk(st->rime_mu);
        RimeSchemaList list{};
        if (api->get_schema_list(&list)) {
            if (list.size && list.list[0].schema_id) id = list.list[0].schema_id;
            api->free_schema_list(&list);
        }
        if (!id.empty()) flat = flatten_config(id + ".schema");
    }
    const std::string live = live_settings(st->core->user_data_dir);
    std::string err = flat ? "" : "读不到部署好的方案";
    std::vector<std::string> names;
    if (const auto text = flatten_config("default")) names = session::FlatConfig::parse(*text).get_list("switcher/save_options");
    std::shared_ptr<Assets> a;
    if (flat) a = load_assets(*flat, id, st->core->user_data_dir, st->core->shared_data_dir, &err);
    std::lock_guard<std::mutex> lk(st->rime_mu);
    b.error = a ? "" : err;
    b.live = live;
    if (a) {                                    // 准备失败时继续用原来的
        a->kept = names;
        a->old_kept = read_kept_options(names);
        b.ready = std::move(a);
    }
    if (!b.stopping) adopt_locked(st);
    if (!b.engine) b.fallback = true;
}

// 把全局中英文状态、按应用的选项和受限输入应用到会话
void apply_options(RimeCoreState * st, RimeSessionState * ss) {
    Session & s = *ss->hollow;
    if (st->has_global_ascii_mode) s.set_option("ascii_mode", st->global_ascii_mode);
    if (st->has_global_ascii_punct) s.set_option("ascii_punct", st->global_ascii_punct);
    for (const auto & [name, on] : read_app_options(st, rime_get_api(), ss->app_id)) s.set_option(name, on);
    if (ss->secure_input) {
        if (!ss->secure_saved_ai_valid) {
            ss->secure_saved_ai_rerank = s.option("ai_rerank");
            ss->secure_saved_no_log = s.option("ai_no_log");
            ss->secure_saved_ai_valid = true;
        }
        s.set_option("ai_no_log", true);
        s.set_option("ai_rerank", false);
    } else if (ss->secure_saved_ai_valid) {
        s.set_option("ai_no_log", ss->secure_saved_no_log);
        s.set_option("ai_rerank", ss->secure_saved_ai_rerank);
        ss->secure_saved_ai_valid = false;
    }
}

Session * session_of(RimeCoreState * st, RimeSessionState * ss) {
    Backend & b = *st->hollow;
    if (b.engine && !b.busy && live_settings(st->core->user_data_dir) != b.live) rebuild(st);   // 改了不用部署的设置
    adopt_locked(st);
    if (!b.engine) return nullptr;
    if (!ss->hollow) {
        ss->hollow = std::make_shared<Session>(b.engine);
        if (std::find(b.sessions.begin(), b.sessions.end(), ss) == b.sessions.end()) b.sessions.push_back(ss);
        apply_options(st, ss);
    }
    return ss->hollow.get();
}

SnapshotData empty() {
    SnapshotData d;
    d.ai_state = rime_core_ai_state();
    return d;
}

void remember_ascii(RimeCoreState * st, const Session & s) {
    st->global_ascii_mode = s.option("ascii_mode");
    st->global_ascii_punct = s.option("ascii_punct");
    st->has_global_ascii_mode = st->has_global_ascii_punct = true;
}

void set_host(RimeSessionState * ss, const Host & h) {
    ss->app_id = h.app_id;
    ss->secure_input = h.secure;
}

}  // namespace

bool wanted(const std::string & user_dir) {
    std::string v;
    if (const char * e = std::getenv("SUZU_ENGINE")) v = e;
    if (v.empty()) std::ifstream(std::filesystem::u8path(user_dir) / "suzu" / "engine") >> v;
    if (v == "rime") return false;
    if (v == "hollow") return true;
#if defined(SUZU_ENGINE_HOLLOW)
    return true;
#else
    return false;
#endif
}

bool active(const RimeCoreState * st) { return st && st->hollow && !st->hollow->fallback; }
bool preparing(const RimeCoreState * st) { return active(st) && !st->hollow->up; }

void wait_ready(RimeCoreState * st) {
    if (!preparing(st) || st->deploy_state == SUZU_DEPLOY_RUNNING) return;
    Backend & b = *st->hollow;
    std::unique_lock<std::mutex> lk(b.worker_mu);
    // 平时不到 0.1 秒；第一次要建词典索引，约 1 秒
    b.first.wait_for(lk, std::chrono::milliseconds(3000), [&] { return b.up || b.fallback || b.stopping || !b.busy; });
}

std::shared_ptr<Backend> create() { return std::make_shared<Backend>(); }

void rebuild(RimeCoreState * st) {
    Backend & b = *st->hollow;
    std::lock_guard<std::mutex> lk(b.worker_mu);
    if (b.stopping) return;
    b.again = true;
    if (b.busy.exchange(true)) return;          // 正在准备：做完接着再来一遍
    if (b.worker.joinable()) b.worker.join();
    b.worker = std::thread([st, &b] {
        for (;;) {
            while (b.again.exchange(false)) prepare(st);
            std::lock_guard<std::mutex> done(b.worker_mu);
            b.first.notify_all();
            if (b.again && !b.stopping) continue;
            b.busy = false;
            return;
        }
    });
}

void shutdown(RimeCoreState * st) {
    Backend & b = *st->hollow;
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(b.worker_mu);
        b.stopping = true;
        t = std::move(b.worker);
    }
    if (t.joinable()) t.join();
    std::lock_guard<std::mutex> lk(st->rime_mu);
    for (RimeSessionState * s : b.sessions) s->hollow.reset();
    b.sessions.clear();
    b.engine.reset();
}

SnapshotData activate(RimeCoreState * st, RimeSessionState * ss, const Host & h) {
    set_host(ss, h);
    note_refreshable_locked(st, h.owner, false);
    Session * s = session_of(st, ss);
    if (!s) return empty();
    s->settle();
    apply_options(st, ss);
    return s->snapshot(false);
}

SnapshotData deactivate(RimeCoreState * st, RimeSessionState * ss, const SuzuSession * owner) {
    note_refreshable_locked(st, owner, false);
    if (!ss->hollow) return empty();
    ss->hollow->leave(Blur::Commit);
    return ss->hollow->snapshot(false);
}

SnapshotData process_key(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t code, int32_t mods) {
    set_host(ss, h);
    Session * s = session_of(st, ss);
    if (!s) return empty();
    // 在算候选之前登记，后台很快算完的结果才不会认到上一键头上。松开键沿用原来的登记
    if (!(mods & kRelease)) {
        const bool editing = (code >= 'a' && code <= 'z') || code == '\'' || code == kBackspace;
        note_refreshable_locked(st, h.owner, editing && !h.secure);
    }
    std::vector<std::pair<std::string, bool>> before;
    for (const auto & name : st->hollow->engine->assets().kept) before.push_back({name, s->option(name)});
    s->key(code, mods);
    for (const auto & [name, on] : before) if (s->option(name) != on) st->hollow->engine->keep(name, !on);   // 用快捷键切换的
    if (!s->composing()) note_refreshable_locked(st, h.owner, false);
    remember_ascii(st, *s);
    return s->snapshot(s->handled());
}

SuzuStatus command(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t cmd, const uint64_t * page_token, int32_t arg,
                   SnapshotData & out) {
    set_host(ss, h);
    if (cmd == SUZU_CMD_HOST_EDIT) {
        const int32_t kind = arg & 0xFF, count = (arg >> 8) + 1;
        if (arg < 0 || kind < SUZU_HOST_EDIT_BACKSPACE || kind > SUZU_HOST_EDIT_OTHER || count > SUZU_HOST_EDIT_MAX_REPEAT)
            return SUZU_E_INVALID_ARGUMENT;
    }
    const bool on_page = cmd == SUZU_CMD_SELECT || cmd == SUZU_CMD_HIGHLIGHT || cmd == SUZU_CMD_FORGET;
    if ((on_page || cmd == SUZU_CMD_SET_CARET) && arg < 0) return SUZU_E_INVALID_ARGUMENT;
    if (page_token && !on_page) return SUZU_E_INVALID_ARGUMENT;
    Session * s = session_of(st, ss);
    if (!s) return SUZU_E_NOT_READY;
    if (cmd != SUZU_CMD_REFRESH) note_refreshable_locked(st, h.owner, false);   // 用户操作了候选：不再补刷
    const uint64_t token = page_token ? *page_token : s->page_token();
    bool ok = true;
    switch (cmd) {
        case SUZU_CMD_REFRESH: ok = claim_refresh_locked(st, h.owner, arg) && s->refresh(); break;
        case SUZU_CMD_SELECT: ok = s->select(token, arg); break;
        case SUZU_CMD_HIGHLIGHT: ok = s->highlight(token, arg); break;
        case SUZU_CMD_FORGET: ok = s->forget(token, arg); break;
        case SUZU_CMD_PAGE_UP: s->page(true); ok = s->handled(); break;
        case SUZU_CMD_PAGE_DOWN: s->page(false); ok = s->handled(); break;
        case SUZU_CMD_COMMIT_COMPOSITION: s->leave(Blur::Commit); ok = s->handled(); break;
        case SUZU_CMD_CLEAR_COMPOSITION: s->leave(Blur::Discard); break;
        case SUZU_CMD_SET_CARET: s->set_caret(arg); break;
        case SUZU_CMD_HOST_EDIT: {
            const int32_t kind = arg & 0xFF;
            s->host_edit(kind == SUZU_HOST_EDIT_BACKSPACE ? logic::EditKey::Backspace
                         : kind == SUZU_HOST_EDIT_DELETE  ? logic::EditKey::Delete
                                                          : logic::EditKey::Other,
                         (arg >> 8) + 1);
            break;
        }
        default: return SUZU_E_INVALID_ARGUMENT;
    }
    out = s->snapshot(ok);
    return SUZU_OK;
}

SuzuStatus commit_result(RimeSessionState * ss, uint64_t commit_id, bool ok) {
    if (ss->hollow) ss->hollow->commit_result(commit_id, ok);
    return SUZU_OK;
}

SnapshotData snapshot(RimeCoreState * st, RimeSessionState * ss) {
    Session * s = session_of(st, ss);
    return s ? s->snapshot(false) : empty();
}

SuzuStatus set_option(RimeCoreState * st, RimeSessionState * ss, const std::string & name, bool value, SnapshotData & out) {
    Session * s = session_of(st, ss);
    if (!s) return SUZU_E_NOT_READY;
    note_refreshable_locked(st, ss->owner, false);
    if (ss->secure_input) {
        if (name == "ai_no_log") value = true;
        if (name == "ai_rerank") value = false;
    }
    s->set_option(name, value);
    if (name == "ascii_mode" || name == "ascii_punct") remember_ascii(st, *s);
    st->hollow->engine->keep(name, value);
    if (st->core->events) st->core->events->post(SUZU_EVENT_OPTION_CHANGED, ss->owner, (value ? "" : "!") + name);
    out = s->snapshot(true);
    return SUZU_OK;
}

SuzuStatus get_option(RimeCoreState * st, RimeSessionState * ss, const std::string & name, bool * out) {
    Session * s = session_of(st, ss);
    if (!s) return SUZU_E_NOT_READY;
    *out = s->option(name);
    return SUZU_OK;
}

SuzuStatus select_schema(RimeCoreState * st, RimeSessionState * ss, const std::string & id, SnapshotData & out) {
    Session * s = session_of(st, ss);
    if (!s) return SUZU_E_NOT_READY;
    if (id != st->hollow->engine->assets().schema_id) return SUZU_E_NOT_FOUND;   // 只有一个方案；双拼等由设置切换
    out = s->snapshot(true);
    return SUZU_OK;
}

void destroy_session(RimeCoreState * st, RimeSessionState * ss) {
    ss->hollow.reset();
    auto & v = st->hollow->sessions;
    v.erase(std::remove(v.begin(), v.end(), ss), v.end());
    adopt_locked(st);
}

bool sync(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    for (RimeSessionState * s : b.sessions) if (s->hollow) s->hollow->settle();   // 刚上屏的词也要带上
    const std::string & ud = st->core->user_data_dir;
    return b.engine && b.engine->sync(sync::sync_dir(ud), sync::installation_id(ud));
}

std::vector<DeletedDict> deleted_words(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return {};
    const Assets & a = b.engine->assets();
    DeletedDict pinyin{a.dict, {}}, table{a.english, {}};
    b.engine->core().words().each([&](const WordKey & k, const UserWords::Record & r) {
        if (r.c >= 0) return;
        const bool t = k.code[0] == '/';
        DeletedDict & d = t ? table : pinyin;
        d.words.push_back({d.name, t ? k.code.substr(1) : k.code, k.code, k.text});
    });
    std::vector<DeletedDict> out{std::move(pinyin)};
    if (!table.name.empty()) out.push_back(std::move(table));
    return out;
}

SuzuStatus restore_word(RimeCoreState * st, const std::string & dict, const std::string & raw_code, const std::string & text, std::string * code) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return SUZU_E_NOT_READY;
    WordKey key{raw_code, text};
    while (!key.code.empty() && key.code.back() == ' ') key.code.pop_back();
    if (dict == b.engine->assets().english && !key.code.empty() && key.code[0] != '/') key.code = "/" + key.code;
    *code = !key.code.empty() && key.code[0] == '/' ? key.code.substr(1) : key.code;
    UserWords & words = b.engine->core().words();
    if (words.restore(key)) return SUZU_OK;
    bool alive = false;                          // 已经恢复过的也算成功
    words.each([&](const WordKey & k, const UserWords::Record &) { alive = alive || (k.code == key.code && k.text == key.text); });
    return alive ? SUZU_OK : SUZU_E_NOT_FOUND;
}

std::string status_fields(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    const Backend & b = *st->hollow;
    const std::string down = b.fallback ? "true" : "false";
    const std::string head = b.engine ? b.engine->status_fields() : "\"engine\":\"hollow\",\"loading\":" + std::string(b.fallback ? "false" : "true");
    return head + ",\"fallback\":" + down + ",\"prepare_error\":" + json::quote(b.error);
}

}  // namespace suzu::input::hollow
