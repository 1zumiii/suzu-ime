#include "hollow/backend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

#include "dicts/install.h"
#include "dicts/user_dicts.h"
#include "hollow/engine.h"
#include "hollow/platform.h"
#include "native/ai_link.h"
#include "native/global_init.h"
#include "native/global_state.h"
#include "settings/installation.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"
#include "api/core_internal.h"
#include "backend/core_backend.h"
#include "backend/core_state.h"

namespace suzu::input::hollow {

struct Backend {
    std::shared_ptr<Engine> engine;
    std::shared_ptr<const Assets> ready;        // 准备好、还没换上的
    std::vector<RimeSessionState *> sessions;   // 引擎换掉时要放下的会话
    std::string error;                          // 最近一次准备失败的原因
    std::atomic<bool> rejected{false};          // 磁盘上的配置有误，正在用的是之前的或内置的
    bool builtin = false;                       // 用户目录里的方案或词典用不了，正在用内置的
    std::vector<std::string> notes;             // 正在用的配置里已知的问题
    std::vector<std::string> refused;           // 上一次因为这些问题没有换上
    std::vector<config::Source> watch;          // 用过与找过的文件：变了就在后台重新准备
    std::chrono::steady_clock::time_point checked;
    bool announce = false;                      // 换上后通知前端
    int swaps = 0;                              // 换上过几次，供诊断
    std::atomic<bool> up{false};                // 换上过引擎
    std::condition_variable first;              // 一轮准备做完了。配 worker_mu

    std::mutex worker_mu;
    std::thread worker;
    std::thread sync_worker;
    std::thread recover_worker;                 // 看一眼同步目录里自己的快照，丢过词就补回来
    std::set<std::string> recovered;            // 看过快照的词典
    bool recovering = false;                    // 由 rime_mu 保护
    std::atomic<bool> force_index{false};
    std::atomic<bool> again{false}, busy{false}, stopping{false}, syncing{false};
};

namespace {

bool composing(const Backend & b) {
    return std::any_of(b.sessions.begin(), b.sessions.end(), [](const RimeSessionState * s) { return s->hollow && s->hollow->composing(); });
}

// 换上引擎后，在后台从自己的快照补回丢过的词。同步目录可能很慢，读的时候不持锁，也不耽误先打字。持有 rime_mu
void recover_later_locked(RimeCoreState * st) {
    Backend & b = *st->hollow;
    if (b.stopping || b.recovering) return;     // 正在看的那个看完会接着看新的
    Recovery plan = b.engine->plan_recovery(b.recovered);
    if (plan.dicts.empty()) return;
    if (b.recover_worker.joinable()) b.recover_worker.join();   // 上一个已经做完，不会再要锁
    b.recovering = true;
    b.recover_worker = std::thread([st, &b, plan = std::move(plan)]() mutable {
        for (;;) {
            read_snapshots(plan);
            std::lock_guard<std::mutex> lk(st->rime_mu);
            if (b.engine && !b.stopping) {
                b.engine->recover(plan, b.recovered);
                if (plan.reached) plan = b.engine->plan_recovery(b.recovered);
                else plan.dicts.clear();        // 不在这里反复等，同步前再看
            }
            if (!b.engine || b.stopping || plan.dicts.empty()) { b.recovering = false; return; }
        }
    });
}

// 有准备好的新资源、又没有会话在组字：换上。原来的先整个放下，用户词文件不会同时有两个写入者
void adopt_locked(RimeCoreState * st) {
    Backend & b = *st->hollow;
    if (!b.ready || composing(b)) return;
    const auto t0 = std::chrono::steady_clock::now();
    for (RimeSessionState * s : b.sessions) {   // 各输入框切换过的开关带到新引擎
        if (!s->hollow) continue;
        s->hollow_options.clear();
        for (const auto & name : b.engine->assets().options_all) s->hollow_options.push_back({name, s->hollow->option(name) && !(name == "ascii_mode" && s->hollow->ascii_by_caps())});
        for (const char * name : {"ai_no_log", "ai_rerank"}) s->hollow_options.push_back({name, s->hollow->option(name)});
        s->hollow.reset();
    }
    b.engine.reset();
    const auto t1 = std::chrono::steady_clock::now();
    native::native_global_init(st->core->user_data_dir, st->core->shared_data_dir);
    static std::string last_dir;                // 词对记录在进程内只有一份：换了用户目录要重新读
    if (!last_dir.empty() && last_dir != st->core->user_data_dir) logic::shared().pairs.reset_all();
    last_dir = st->core->user_data_dir;
    b.engine = std::make_shared<Engine>(std::exchange(b.ready, nullptr), native::global_state(), &native::ai_backend());
    b.swaps++;
    b.up = true;
    recover_later_locked(st);
    // 换引擎时所有程序都打不了字，平时几毫秒
    const auto ms = [](auto a, auto z) { return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(z - a).count()); };
    if (const auto t2 = std::chrono::steady_clock::now(); ms(t0, t2) >= 200) platform_slow_swap(ms(t0, t1), ms(t1, t2));
    // 换上的这一份之后又有改动、还要再准备一遍：等那一遍的结果
    if (std::exchange(b.announce, false) && !b.again && st->core->events) st->core->events->post(SUZU_EVENT_DEPLOY_SUCCEEDED, nullptr, "auto");
}

// 合并配置、准备词典与各种表。只读写文件，不碰正在用的引擎；最后一步才加锁换上
void prepare(RimeCoreState * st) {
    Backend & b = *st->hollow;
    const std::string & ud = st->core->user_data_dir, & sd = st->core->shared_data_dir;
    platform_prepare(ud, sd);
    const bool force = b.force_index.exchange(false);
    if (force) {
        const auto marker = std::filesystem::u8path(ud) / "suzu" / "index" / "generation";
        const auto generation = std::chrono::system_clock::now().time_since_epoch().count();
        if (!write_file(marker.u8string(), std::to_string(generation))) {
            std::lock_guard<std::mutex> lk(st->rime_mu);
            b.rejected = true;
            b.error = "无法写入词库索引目录";
            if (st->core->events) st->core->events->post(SUZU_EVENT_DEPLOY_FAILED, nullptr, b.error);
            return;
        }
    }
    // 导入词库的安装标记：装上后就没有了，之后再出现才是新的改动
    const std::string mark = (std::filesystem::u8path(ud) / "suzu_dicts" / "next.txt").u8string();
    config::Source next = config::stat_source(mark);
    dicts::prepare(ud);                         // 用户导入的词库启用状态变了：装上新的一份
    if (const auto now = config::stat_source(mark); now.size < 0) next = now;

    {
        // 什么都没变：不重读，也不换引擎，只把现在的结果再报一次。连点多少次都一样
        std::lock_guard<std::mutex> lk(st->rime_mu);
        dicts::Pending p;
        if (!force && b.up && !dicts::read_pending(ud, &p) && !config::changed(b.watch)) {
            b.checked = std::chrono::steady_clock::now();
            if (b.ready || b.again || !st->core->events) return;       // 还没换上的那份换上时会通知
            if (b.rejected) st->core->events->post(SUZU_EVENT_DEPLOY_FAILED, nullptr, b.error);
            else st->core->events->post(SUZU_EVENT_DEPLOY_SUCCEEDED, nullptr, "auto");
            return;
        }
    }

    std::vector<config::Source> watch;
    std::vector<std::string> notes;
    std::string err;
    std::shared_ptr<Assets> a = load_assets(ud, sd, Overrides::All, &watch, &notes, &err);
    watch.push_back(next);
    if (dicts::Pending p; dicts::read_pending(ud, &p)) {   // 新装的词库：查得到样例词才算数，否则退回上一份
        const bool found = a && (p.pack.empty() || p.samples.empty() ||
                                 std::any_of(p.samples.begin(), p.samples.end(), [&](const auto & w) { return has_word(*a->words, w.second, w.first); }));
        if (found) {
            dicts::commit_pending(ud);
            platform_lexicon_changed();
        } else if (dicts::rollback_pending(ud, a ? "lookup_failed" : "build_failed")) {
            b.again = true;
            return;
        }
    }
    // 还没有能用的引擎：先不看用户目录里与内置同名的方案和词典（设置与补丁照用），再不行就只用内置的，保证能打字
    bool builtin = false;
    for (const Overrides how : {Overrides::PatchesOnly, Overrides::None}) {
        if (a || (b.up && !b.builtin)) break;   // b.builtin 只在这个线程上改
        std::vector<config::Source> more;
        std::string ignored;
        a = load_assets(ud, sd, how, &more, &notes, &ignored);
        watch.insert(watch.end(), more.begin(), more.end());
        builtin = a != nullptr;
    }
    const std::vector<std::string> indexes = a && !builtin ? a->indexes : std::vector<std::string>();
    // 旧用户词库只在换上引擎时导入，所以也要看着：从别的输入法迁移过来的词不必重启就能用
    if (a) for (const std::string & name : {a->dict, a->english})
        if (!name.empty()) watch.push_back(config::stat_source((std::filesystem::u8path(ud) / std::filesystem::u8path(name + ".userdb") / "CURRENT").u8string()));
    {
        std::lock_guard<std::mutex> lk(st->rime_mu);
        const auto in = [](const std::vector<std::string> & v, const std::string & n) { return std::find(v.begin(), v.end(), n) != v.end(); };
        const auto touched = [&](const std::string & note) {      // 这次改动的文件里，有没有出问题的那个
            return std::any_of(watch.begin(), watch.end(), [&](const config::Source & s) {
                return std::find(b.watch.begin(), b.watch.end(), s) == b.watch.end() &&
                       note.rfind(std::filesystem::u8path(s.path).filename().u8string() + " ", 0) == 0;
            });
        };
        // 刚改坏的配置不换上，接着用原来的。已经挡过一次、用户转去改别的了，就不再挡着；一直就有的问题也不挡
        const auto fresh = std::find_if(notes.begin(), notes.end(), [&](const auto & n) { return !in(b.notes, n) && (!in(b.refused, n) || touched(n)); });
        if (a && b.up && !builtin && fresh != notes.end()) { err = *fresh; a.reset(); b.refused = notes; }
        b.watch = std::move(watch);
        b.checked = std::chrono::steady_clock::now();
        b.error = a && !builtin ? (notes.empty() ? "" : notes[0]) : err;
        b.rejected = !a || builtin;
        if (a) {
            // 设置页从这里读生效值
            const std::string built = (std::filesystem::u8path(ud) / "build" / std::filesystem::u8path(a->schema_id + ".schema.yaml")).u8string();
            std::ifstream in(std::filesystem::u8path(built), std::ios::binary);
            if (std::string{std::istreambuf_iterator<char>(in), {}} != a->yaml) { in.close(); write_file(built, a->yaml); }
            a->yaml.clear();
            b.notes = std::move(notes);
            b.refused.clear();
            b.announce = (b.announce || b.up) && !builtin;
            b.builtin = builtin;
            b.ready = std::move(a);
        }
        if (b.rejected && !b.again && st->core->events) st->core->events->post(SUZU_EVENT_DEPLOY_FAILED, nullptr, err);
        if (!b.stopping) adopt_locked(st);
        if (b.rejected || b.stopping) return;
    }
    if (!indexes.empty()) platform_index_ready(index_dir(ud), indexes);
}

// 停在没有组字的时候看一眼文件有没有变，最多每秒一次。持有 rime_mu
void check_files(RimeCoreState * st) {
    Backend & b = *st->hollow;
    const auto now = std::chrono::steady_clock::now();
    if (b.busy || now - b.checked < std::chrono::seconds(1)) return;
    b.checked = now;
    if (config::changed(b.watch)) rebuild(st);
}

// 把全局中英文状态和受限输入应用到会话
void apply_options(RimeCoreState * st, RimeSessionState * ss) {
    Session & s = *ss->hollow;
    if (st->has_global_ascii_mode) s.set_option("ascii_mode", st->global_ascii_mode);
    if (st->has_global_ascii_punct) s.set_option("ascii_punct", st->global_ascii_punct);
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
    if (!composing(b)) check_files(st);
    adopt_locked(st);
    if (!b.engine) return nullptr;
    if (!ss->hollow) {
        ss->hollow = std::make_shared<Session>(b.engine);
        if (std::find(b.sessions.begin(), b.sessions.end(), ss) == b.sessions.end()) b.sessions.push_back(ss);
        if (ss->hollow_options.empty()) apply_options(st, ss);
        else for (const auto & [name, on] : std::exchange(ss->hollow_options, {})) ss->hollow->set_option(name, on);
    }
    return ss->hollow.get();
}

SnapshotData empty() {
    SnapshotData d;
    d.ai_state = rime_core_ai_state();
    return d;
}

// 中英文与标点跨输入框保持。开大写带来的英文只算在这个输入框：别的输入框不知道它是大写带来的，
// 关了大写也不会切回中文，用户就一直停在英文里
void remember_ascii(RimeCoreState * st, const Session & s) {
    if (!s.ascii_by_caps()) {
        st->global_ascii_mode = s.option("ascii_mode");
        st->has_global_ascii_mode = true;
    }
    st->global_ascii_punct = s.option("ascii_punct");
    st->has_global_ascii_punct = true;
}

void set_host(RimeSessionState * ss, const Host & h) {
    ss->app_id = h.app_id;
    ss->secure_input = h.secure;
}

}  // namespace

Session * session(RimeCoreState * st, RimeSessionState * ss) { return session_of(st, ss); }
Engine * engine(RimeCoreState * st) { return st->hollow->engine.get(); }

bool preparing(const RimeCoreState * st) { return !st->hollow->up && st->hollow->busy; }
SuzuDeployState deploy_state(const RimeCoreState * st) {
    if (preparing(st)) return SUZU_DEPLOY_RUNNING;
    return st->hollow->rejected ? SUZU_DEPLOY_FAILED : SUZU_DEPLOY_IDLE;
}

void wait_ready(RimeCoreState * st) {
    Backend & b = *st->hollow;
    if (b.up) return;
    std::unique_lock<std::mutex> lk(b.worker_mu);
    // 平时不到 0.1 秒；第一次要建词典索引，约 1 秒
    b.first.wait_for(lk, std::chrono::milliseconds(3000), [&] { return b.up || b.stopping || !b.busy; });
}

void start(RimeCoreState * st, bool announce) {
    const SuzuCore & c = *st->core;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(c.user_data_dir), ec);
    if (!c.log_dir.empty()) std::filesystem::create_directories(std::filesystem::u8path(c.log_dir), ec);
    st->hollow = std::make_shared<Backend>();
    st->hollow->announce = announce;
    platform_start(c.user_data_dir);
    settings::ensure_installation(c.user_data_dir, c.distribution_name, c.distribution_code_name, c.distribution_version);
    rebuild(st);
}

void rebuild(RimeCoreState * st, bool force_index) {
    Backend & b = *st->hollow;
    std::lock_guard<std::mutex> lk(b.worker_mu);
    if (b.stopping) return;
    if (force_index) b.force_index = true;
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
    if (b.sync_worker.joinable()) b.sync_worker.join();
    {
        std::lock_guard<std::mutex> lk(st->rime_mu);
        t = std::move(b.recover_worker);        // stopping 之后不会再起新的
    }
    if (t.joinable()) t.join();
    std::lock_guard<std::mutex> lk(st->rime_mu);
    for (RimeSessionState * s : b.sessions) s->hollow.reset();
    b.sessions.clear();
    b.ready.reset();                            // 之后再有调用也不会换上它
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

static std::chrono::milliseconds since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t);
}

SnapshotData process_key(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t code, int32_t mods) {
    set_host(ss, h);
    Session * s = session_of(st, ss);
    if (!s) return empty();
    // 在算候选之前登记，后台很快算完的结果才不会认到上一键头上。松开键沿用原来的登记
    const int32_t late = std::exchange(st->key_late_ms, 0);
    bool unranked = false;
    const bool editing = !(mods & kRelease) && ((code >= 'a' && code <= 'z') || code == '\'' || code == kBackspace);
    if (!(mods & kRelease)) {
        if (editing) unranked = st->pace.arrive(std::chrono::steady_clock::now(), std::chrono::milliseconds(late)) && !h.secure && s->option("ai_rerank");
        note_refreshable_locked(st, h.owner, editing && !h.secure, unranked);
    }
    std::vector<std::pair<std::string, bool>> before;
    for (const auto & name : st->hollow->engine->assets().kept) before.push_back({name, s->option(name)});
    const auto from = std::chrono::steady_clock::now();
    s->key(code, mods, unranked);
    if (editing && !unranked) st->pace.ranked(since(from));
    for (const auto & [name, on] : before) if (s->option(name) != on) st->hollow->engine->keep(name, !on);   // 用快捷键切换的
    if (!s->composing()) {
        note_refreshable_locked(st, h.owner, false);
        st->pace.ranked(std::chrono::milliseconds(0));     // 下一段从短编码打起，排得快
    } else if (unranked) {
        refresh_after_locked(st, st->pace.settle());
    }
    remember_ascii(st, *s);
    return s->snapshot(s->handled());
}

SuzuStatus command(RimeCoreState * st, RimeSessionState * ss, const Host & h, int32_t cmd, const uint64_t * page_token, int32_t arg,
                   SnapshotData & out) {
    set_host(ss, h);
    if (cmd == SUZU_CMD_HOST_EDIT) {
        const int32_t kind = arg & 0xFF, count = (arg >> 8) + 1;
        if (arg < 0 || kind < SUZU_HOST_EDIT_BACKSPACE || kind > SUZU_HOST_EDIT_WORD || count > SUZU_HOST_EDIT_MAX_REPEAT)
            return SUZU_E_INVALID_ARGUMENT;
    }
    const bool on_page = cmd == SUZU_CMD_SELECT || cmd == SUZU_CMD_HIGHLIGHT || cmd == SUZU_CMD_FORGET;
    if ((on_page || cmd == SUZU_CMD_SET_CARET) && arg < 0) return SUZU_E_INVALID_ARGUMENT;
    if (page_token && !on_page) return SUZU_E_INVALID_ARGUMENT;
    Session * s = session_of(st, ss);
    if (!s) return SUZU_E_NOT_READY;
    if (cmd == SUZU_CMD_KEY_LATE) {
        if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
        st->key_late_ms = arg;
        out = s->snapshot(true);
        return SUZU_OK;
    }
    if (cmd != SUZU_CMD_REFRESH) note_refreshable_locked(st, h.owner, false);   // 用户操作了候选：不再补刷
    const uint64_t token = page_token ? *page_token : s->page_token();
    bool ok = true;
    switch (cmd) {
        case SUZU_CMD_REFRESH: {
            const bool full = s->unranked();
            const auto from = std::chrono::steady_clock::now();
            ok = claim_refresh_locked(st, h.owner, arg) && s->refresh();
            if (ok && full) st->pace.ranked(since(from));
            break;
        }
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
                         : kind == SUZU_HOST_EDIT_WORD    ? logic::EditKey::Word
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

void settings_changed(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    if (st->hollow->busy) return rebuild(st);   // 正在准备的那份可能没赶上这次改动：做完再来一遍
    st->hollow->checked = {};
    check_files(st);                            // 正在组字也先准备，等打完再换上
}

SuzuStatus start_sync(RimeCoreState * st, std::shared_ptr<UserSyncResult> result) {
    Backend & b = *st->hollow;
    std::lock_guard<std::mutex> lk(st->rime_mu);
    if (!b.engine || b.stopping || b.syncing || b.recovering) return SUZU_E_NOT_READY;   // 自己的快照还没看过，不能先盖掉
    if (b.sync_worker.joinable()) b.sync_worker.join();
    if (!result) {
        result = std::make_shared<UserSyncResult>();
        result->manual = true;
    }
    b.syncing = true;
    b.sync_worker = std::thread([st, &b, result] {
        const std::string & ud = st->core->user_data_dir;
        settings::backup_config_files(ud);
        // 读写同步目录时不持锁，免得网盘慢时打不了字
        // 启动时同步目录没连上，自己的快照就还没看过：先补回来，再写出自己的
        Recovery own;
        {
            std::lock_guard<std::mutex> hold(st->rime_mu);
            if (b.engine) own = b.engine->plan_recovery(b.recovered);
        }
        if (!own.dicts.empty()) {
            read_snapshots(own);
            std::lock_guard<std::mutex> hold(st->rime_mu);
            if (b.engine) b.engine->recover(own, b.recovered);
        }
        std::optional<SyncJob> job;
        {
            std::lock_guard<std::mutex> hold(st->rime_mu);
            if (b.engine) job = b.engine->begin_sync(sync::sync_dir(ud), sync::installation_id(ud));
        }
        bool ok = false;
        if (job) {
            read_peers(*job);
            {
                std::lock_guard<std::mutex> hold(st->rime_mu);
                for (RimeSessionState * s : b.sessions) if (s->hollow) s->hollow->settle();   // 刚上屏的词也要带上
                if (b.engine) b.engine->merge_peers(*job);
                else job->ok = false;
            }
            ok = write_own(*job);
        }
        b.syncing = false;
        result->status.store(ok ? SUZU_OK : SUZU_E_IO);
        if (result->manual && st->core->events) st->core->events->post(ok ? SUZU_EVENT_SYNC_SUCCEEDED : SUZU_EVENT_SYNC_FAILED, nullptr, {});
    });
    return SUZU_OK;
}
bool syncing(const RimeCoreState * st) { return st->hollow->syncing; }

SuzuStatus exchange_words(RimeCoreState * st, const std::string * remote, std::string * before, std::string * after, uint64_t * tick) {
    LegacyWords words;
    if (remote) {
        words = parse_snapshot(*remote, "");
        if (words.damaged) return SUZU_E_VALIDATION;
        // 以最近一条词的时刻为准。文件头里的可能更晚（学了又撤回），并进来后重启就读不回那么晚
        words.tick = 0;
        for (const auto & e : words.entries) words.tick = std::max(words.tick, e.rec.t);
    }
    Backend & b = *st->hollow;
    std::lock_guard<std::mutex> lk(st->rime_mu);
    if (!b.engine || b.stopping || b.recovering) return SUZU_E_NOT_READY;   // 丢过的词还没补回来，不能先并入别人的
    for (RimeSessionState * s : b.sessions) if (s->hollow) s->hollow->settle();   // 刚上屏的词也要带上
    return b.engine->exchange_words(remote ? &words : nullptr, before, after, tick) ? SUZU_OK : SUZU_E_IO;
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

SuzuStatus restore_word(RimeCoreState * st, const std::string & dict, const std::string & raw_code, const std::string & text, std::string * code, bool * already) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return SUZU_E_NOT_READY;
    WordKey key{raw_code, text};
    while (!key.code.empty() && key.code.back() == ' ') key.code.pop_back();
    if (dict == b.engine->assets().english && !key.code.empty() && key.code[0] != '/') key.code = "/" + key.code;
    *code = !key.code.empty() && key.code[0] == '/' ? key.code.substr(1) : key.code;
    UserWords & words = b.engine->core().words();
    if (words.restore(key)) return words.saved() ? SUZU_OK : SUZU_E_IO;
    words.each([&](const WordKey & k, const UserWords::Record &) { *already = *already || (k.code == key.code && k.text == key.text); });
    if (!*already) return SUZU_E_NOT_FOUND;
    return words.save() ? SUZU_OK : SUZU_E_IO;      // 已经恢复过的也算成功；上次没写进去的再写一次
}

bool phrases(RimeCoreState * st, std::vector<Phrase> * out, std::map<int, uint64_t> * activity) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return false;
    std::vector<std::pair<uint64_t, Phrase>> found;
    Core & core = b.engine->core();
    core.phrases().each([&](const WordKey & k, const UserWords::Record & r) {
        if (core.phrase_shown(k, r)) found.push_back({r.t, {k.code, k.text, r.c, core.phrases().day_of(r.t)}});
    });
    std::sort(found.begin(), found.end(), [](const auto & x, const auto & y) { return x.first > y.first; });
    for (auto & f : found) out->push_back(std::move(f.second));
    *activity = core.phrases().activity();
    return true;
}

SuzuStatus remove_phrases(RimeCoreState * st, const std::vector<std::pair<std::string, std::string>> & items, size_t * removed) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return SUZU_E_NOT_READY;
    Core & core = b.engine->core();
    std::vector<WordKey> keys;
    for (const auto & [code, text] : items) keys.push_back({code, text});
    *removed = core.forget_phrases(std::move(keys));
    return core.phrases().saved() && core.words().saved() ? SUZU_OK : SUZU_E_IO;
}

SuzuStatus clear_phrases(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    Backend & b = *st->hollow;
    if (!b.engine) return SUZU_E_NOT_READY;
    b.engine->core().phrases().clear();
    return b.engine->core().phrases().saved() ? SUZU_OK : SUZU_E_IO;
}

std::shared_ptr<const session::FlatConfig> schema_config(RimeCoreState * st, const std::string & id) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    const Backend & b = *st->hollow;
    return b.engine && id == b.engine->assets().schema_id + ".schema" ? b.engine->assets().config : nullptr;
}

std::string status_fields(RimeCoreState * st) {
    std::lock_guard<std::mutex> lk(st->rime_mu);
    const Backend & b = *st->hollow;
    const std::string down = b.builtin ? "true" : "false";
    const std::string head = b.engine ? b.engine->status_fields() : "\"input_engine\":\"hollow\",\"loading\":" + std::string(preparing(st) ? "true" : "false");
    return head + ",\"fallback\":" + down + ",\"swaps\":" + std::to_string(b.swaps) + ",\"prepare_error\":" + json::quote(b.error);
}

}  // namespace suzu::input::hollow
