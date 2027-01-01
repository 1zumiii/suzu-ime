#include "mobile/host.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>

#include "addons/addon_util.h"
#include "api/core_internal.h"
#include "config/loader.h"
#include "hollow/backend.h"
#include "hollow/engine.h"
#include "backend/core_state.h"
#include "session/flat_config.h"
#include "sync/userdb_sync.h"

namespace suzu::input::mobile {

namespace {
constexpr char kNoSchema[] = ".default";
}

struct Host::Impl {
    SuzuCore core;
    RimeSessionState ss;                        // 由后端登记，要在后端停下之后才能释放
    Listener listener;
    std::atomic<bool> asked{false};             // start() 之后还没有报过结果
    std::string commit, error;                  // 由 rime_mu 保护

    RimeCoreState * st() { return core.rime.get(); }
    bool running() { return core.rime->hollow != nullptr; }

    static void on_event(void * self, SuzuEventType type, SuzuSession *, const char * detail) {
        auto & im = *static_cast<Impl *>(self);
        if (type == SUZU_EVENT_DEPLOY_FAILED || type == SUZU_EVENT_SYNC_FAILED) {
            std::lock_guard<std::mutex> lk(im.st()->rime_mu);
            im.error = detail ? detail : "";
        }
        switch (type) {
        case SUZU_EVENT_DEPLOY_SUCCEEDED: {
            const SnapshotData d = im.view();
            im.listener(Notice::Schema, d.schema_id + "/" + d.schema_name);
            if (im.asked.exchange(false)) im.listener(Notice::Deploy, "success");
            break;
        }
        case SUZU_EVENT_DEPLOY_FAILED:
            im.asked = false;
            im.listener(Notice::Deploy, "failure");
            break;
        case SUZU_EVENT_SYNC_FAILED: im.listener(Notice::Deploy, "failure"); break;
        case SUZU_EVENT_SYNC_SUCCEEDED: im.listener(Notice::Deploy, "success"); break;
        default: break;
        }
    }

    // 在会话上做一件事：收下上屏文字，记下变了的开关。没有会话时返回空
    template <class F> auto on_session(F && f) -> std::optional<decltype(f(std::declval<hollow::Session &>()))> {
        std::vector<std::string> changed;
        std::optional<decltype(f(std::declval<hollow::Session &>()))> r;
        {
            std::lock_guard<std::mutex> lk(st()->rime_mu);
            hollow::Session * s = running() ? hollow::session(st(), &ss) : nullptr;
            if (!s) return r;
            const auto names = hollow::engine(st())->assets().options_all;
            std::vector<bool> before;
            for (const auto & n : names) before.push_back(s->option(n));
            r = f(*s);
            collect(s->snapshot(false));
            for (size_t i = 0; i < names.size(); i++)
                if (const bool now = s->option(names[i]); now != before[i]) changed.push_back((now ? "" : "!") + names[i]);
        }
        for (const auto & n : changed) listener(Notice::Option, n);
        return r;
    }
    // 安卓上屏总能成功：马上学习，进程随时被杀也不会丢
    void collect(const SnapshotData & d) {
        if (!d.commit_text) return;
        commit += *d.commit_text;
        ss.hollow->settle();
    }

    SnapshotData view() {
        std::lock_guard<std::mutex> lk(st()->rime_mu);
        hollow::Session * s = running() ? hollow::session(st(), &ss) : nullptr;
        if (!s) {
            SnapshotData d;
            d.schema_id = d.schema_name = kNoSchema;
            return d;
        }
        SnapshotData d = s->snapshot(false);
        collect(d);
        d.commit_text.reset();
        return d;
    }

    template <class F> auto on_engine(F && f) -> std::optional<decltype(f(std::declval<hollow::Engine &>()))> {
        if (!running()) return std::nullopt;
        hollow::wait_ready(st());
        std::lock_guard<std::mutex> lk(st()->rime_mu);
        hollow::Engine * e = hollow::engine(st());
        if (!e) return std::nullopt;
        return f(*e);
    }
};

Host::Host(std::string shared_dir, std::string user_dir, std::string version, Listener listener) : impl_(std::make_unique<Impl>()) {
    SuzuCore & c = impl_->core;
    c.shared_data_dir = std::move(shared_dir);
    c.user_data_dir = std::move(user_dir);
    c.app_name = "rime.trime";
    c.distribution_name = "Trime";
    c.distribution_code_name = "trime";
    c.distribution_version = std::move(version);
    impl_->listener = std::move(listener);
    c.events = std::make_unique<EventQueue>(&Impl::on_event, impl_.get());
    c.rime.reset(new RimeCoreState());
    c.rime->core = &c;
}

Host::~Host() { stop(); }

void Host::stop() {
    if (impl_->running()) hollow::shutdown(impl_->st());
    impl_->core.events->stop();
}

void Host::start(bool force_index) {
    impl_->asked = true;
    if (!impl_->running()) return hollow::start(impl_->st(), true);
    impl_->listener(Notice::Deploy, "start");
    hollow::rebuild(impl_->st(), force_index);
}

std::string Host::error() {
    std::lock_guard<std::mutex> lk(impl_->st()->rime_mu);
    return impl_->error;
}

bool Host::sync() {
    if (!impl_->running()) return false;
    hollow::wait_ready(impl_->st());
    return hollow::start_sync(impl_->st(), nullptr) == SUZU_OK;
}

SuzuStatus Host::exchange_words(const std::string * remote, std::string * before, std::string * after, uint64_t * tick) {
    if (!impl_->running()) return SUZU_E_NOT_READY;
    hollow::wait_ready(impl_->st());
    return hollow::exchange_words(impl_->st(), remote, before, after, tick);
}

bool Host::key(int code, int mods) {
    if (!impl_->running()) return false;
    hollow::wait_ready(impl_->st());
    static const std::string app;
    return impl_->on_session([&](hollow::Session & s) {
        // 触屏上光标容易被碰到最前面，前面没有可删的：退格改从末尾删，不让它毫无反应
        if (code == 0xff08 && !mods && s.composing() && s.caret() == 0) s.set_caret(1 << 20);
        const SnapshotData d = hollow::process_key(impl_->st(), &impl_->ss, {nullptr, app, false}, code, mods);
        impl_->collect(d);
        return d.handled;
    }).value_or(false);
}

bool Host::keys(const std::string & sequence) {
    std::vector<std::pair<int, int>> list;
    for (size_t i = 0; i < sequence.size(); i++) {
        const size_t end = sequence[i] == '{' ? sequence.find('}', i) : std::string::npos;
        if (end == std::string::npos) {
            const auto c = static_cast<unsigned char>(sequence[i]);
            if (c < 0x20 || c > 0x7e) return false;
            list.push_back({c, 0});
            continue;
        }
        const auto k = addons::parse_key_spec(std::string_view(sequence).substr(i, end - i + 1));
        if (!k.valid) return false;
        list.push_back({k.keycode, k.mask});
        i = end;
    }
    for (const auto & [code, mods] : list) key(code, mods);
    return true;
}

std::vector<std::pair<std::string, std::string>> Host::candidates(size_t start, size_t limit) {
    return impl_->on_session([&](hollow::Session & s) { return s.list(start, limit); }).value_or(std::vector<std::pair<std::string, std::string>>());
}

int Host::highlighted() {
    const SnapshotData d = impl_->view();
    return d.highlighted < 0 ? -1 : static_cast<int>(d.page_no * d.page_size) + d.highlighted;
}

namespace {
// 第 index 个候选在哪一页的第几个；没有这个候选时不做
template <class F> bool at(hollow::Session & s, RimeCoreState * st, size_t index, F && f) {
    const uint64_t token = s.token_of(index);
    if (!token) return false;
    const size_t size = static_cast<size_t>(hollow::engine(st)->assets().options.page_size);
    return f(token, static_cast<int>(index % size));
}
}  // namespace

bool Host::select(size_t index) {
    return impl_->on_session([&](hollow::Session & s) {
        return at(s, impl_->st(), index, [&](uint64_t t, int i) { return s.select(t, i); });
    }).value_or(false);
}
bool Host::forget(size_t index) {
    return impl_->on_session([&](hollow::Session & s) {
        return at(s, impl_->st(), index, [&](uint64_t t, int i) { return s.forget(t, i); });
    }).value_or(false);
}
bool Host::act(size_t index, const std::string & action) {
    return impl_->on_session([&](hollow::Session & s) {
        return at(s, impl_->st(), index, [&](uint64_t t, int i) { return s.act(t, i, action); });
    }).value_or(false);
}
bool Host::page(bool backward) {
    return impl_->on_session([&](hollow::Session & s) { return s.composing() && (s.page(backward), s.handled()); }).value_or(false);
}

bool Host::commit() {
    return impl_->on_session([&](hollow::Session & s) { return s.composing() && (s.leave(Blur::Commit), true); }).value_or(false);
}
void Host::clear() {
    impl_->on_session([&](hollow::Session & s) { return s.composing() && (s.leave(Blur::Discard), true); });
}
void Host::set_caret(int pos) {
    impl_->on_session([&](hollow::Session & s) { s.set_caret(pos); return true; });
}
int Host::caret() {
    return impl_->on_session([&](hollow::Session & s) { return s.caret(); }).value_or(0);
}
std::string Host::input() { return impl_->view().raw_input.value_or(""); }
SnapshotData Host::view() { return impl_->view(); }
std::string Host::take_commit() {
    impl_->view();
    std::lock_guard<std::mutex> lk(impl_->st()->rime_mu);
    return std::exchange(impl_->commit, {});
}

uint64_t Host::late() {
    return impl_->on_session([&](hollow::Session & s) { return s.composing() && s.late() ? s.query_id() : 0; }).value_or(0);
}
bool Host::refresh(uint64_t query) {
    return impl_->on_session([&](hollow::Session & s) { return query && s.query_id() == query && s.refresh(); }).value_or(false);
}

void Host::set_option(const std::string & name, bool value) {
    if (name.empty() || !impl_->running()) return;
    hollow::wait_ready(impl_->st());
    {
        std::lock_guard<std::mutex> lk(impl_->st()->rime_mu);
        SnapshotData d;
        if (hollow::set_option(impl_->st(), &impl_->ss, name, value, d) != SUZU_OK) return;
        impl_->collect(d);
    }
    impl_->listener(Notice::Option, (value ? "" : "!") + name);   // 值没变也通知，前端据此刷新按钮
}
bool Host::option(const std::string & name) {
    return impl_->on_session([&](hollow::Session & s) { return s.option(name); }).value_or(false);
}
void Host::host_edit(int kind, int count) {
    const auto k = kind == SUZU_HOST_EDIT_BACKSPACE ? logic::EditKey::Backspace : kind == SUZU_HOST_EDIT_DELETE ? logic::EditKey::Delete
                 : kind == SUZU_HOST_EDIT_WORD ? logic::EditKey::Word : logic::EditKey::Other;
    impl_->on_session([&](hollow::Session & s) { s.host_edit(k, std::max(1, count)); return true; });
}

std::shared_ptr<const session::FlatConfig> Host::config(const std::string & id) {
    if (id != "default" && impl_->running())      // 正在用的方案直接给出现成的
        if (auto c = hollow::schema_config(impl_->st(), id + ".schema")) return c;
    config::Loader loader({impl_->core.user_data_dir, impl_->core.shared_data_dir});
    std::string err;
    const auto flat = loader.flat(id == "default" ? id : id + ".schema", &err);
    return flat ? std::make_shared<session::FlatConfig>(session::FlatConfig::parse(*flat)) : nullptr;
}

namespace {
template <class F> std::string take_json(F && f) {
    char * out = nullptr;
    const SuzuStatus st = f(&out);
    std::string s = out ? out : "{\"status\":" + std::to_string(static_cast<int>(st)) + ",\"error\":\"词库不可用\"}";
    std::free(out);
    return s;
}
}  // namespace

std::string Host::deleted_words(const std::string & query, int offset, int limit) {
    if (impl_->running()) hollow::wait_ready(impl_->st());
    return take_json([&](char ** out) { return rime_core_deleted_words_list_json(impl_->st(), query.c_str(), offset, limit, out); });
}
std::string Host::restore_deleted(const std::string & dict, const std::string & raw_code, const std::string & text) {
    return take_json([&](char ** out) { return rime_core_deleted_word_restore_json(impl_->st(), dict.c_str(), raw_code.c_str(), text.c_str(), out); });
}

std::string Host::phrases(const SuzuPhraseFilter & filter, int offset, int limit) {
    if (impl_->running()) hollow::wait_ready(impl_->st());
    return take_json([&](char ** out) { return rime_core_phrases_list_json(impl_->st(), &filter, offset, limit, out); });
}
int Host::remove_phrases(const std::string & items) {
    int32_t n = 0;
    return rime_core_phrases_remove(impl_->st(), items.c_str(), &n) == SUZU_OK ? n : -1;
}
int Host::remove_phrases_matching(const SuzuPhraseFilter & filter, const std::string & keep) {
    int32_t n = 0;
    return rime_core_phrases_remove_matching(impl_->st(), &filter, keep.c_str(), &n) == SUZU_OK ? n : -1;
}
bool Host::clear_phrases() { return rime_core_phrases_clear(impl_->st()) == SUZU_OK; }

std::vector<std::string> Host::dictionaries() {
    return impl_->on_engine([](hollow::Engine & e) {
        std::vector<std::string> v;
        for (const auto & [name, prefix] : e.dicts()) v.push_back(name);
        return v;
    }).value_or(std::vector<std::string>());
}
bool Host::backup(const std::string & dict) {
    const std::string & ud = impl_->core.user_data_dir;
    const std::string id = sync::installation_id(ud);
    if (id.empty()) return false;
    const std::string path = (std::filesystem::u8path(sync::sync_dir(ud)) / id / std::filesystem::u8path(dict + ".userdb.txt")).u8string();
    return impl_->on_engine([&](hollow::Engine & e) { return e.backup(dict, path, id); }).value_or(false);
}
int Host::restore(const std::string & file) {
    return impl_->on_engine([&](hollow::Engine & e) { return e.restore(file); }).value_or(-1);
}
int Host::export_text(const std::string & dict, const std::string & file) {
    return impl_->on_engine([&](hollow::Engine & e) { return e.export_text(dict, file); }).value_or(-1);
}
int Host::import_text(const std::string & dict, const std::string & file) {
    return impl_->on_engine([&](hollow::Engine & e) { return e.import_text(dict, file); }).value_or(-1);
}
int Host::import_old(const std::string & dict) {
    return impl_->on_engine([&](hollow::Engine & e) { return e.import_old(dict); }).value_or(-1);
}

}  // namespace suzu::input::mobile
