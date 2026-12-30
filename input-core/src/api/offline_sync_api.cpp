// 离线同步的 C 接口（ime-303）。见 sync/folder_sync.h。
#include <functional>
#include <string>
#include <utility>

#include "api/core_internal.h"
#include "api/sync_internal.h"
#include "sync/space_code.h"
#include "sync/store.h"
#include "util/json_lite.h"

#if defined(SUZU_HAS_AI)
#include "addons/cold_word_drop.h"
#endif

namespace sy = suzu::input::sync;
namespace json = suzu::input::json;

namespace {

class DesktopFolderHost final : public sy::FolderHost {
public:
    explicit DesktopFolderHost(SuzuCore * core) : core_(core) {}

    bool exchange_words(const std::string * remote, std::string * before, std::string * after, uint64_t * tick, std::string * err) override {
        const SuzuStatus s = suzu::input::rime_core_exchange_words(core_->rime.get(), remote, before, after, tick);
        if (s == SUZU_OK) return true;
        *err = s == SUZU_E_NOT_READY ? "输入法还没有准备好" : s == SUZU_E_VALIDATION ? "对方的词频格式错误" : "读写不了本机的词频";
        return false;
    }

    void with_cold_file(const std::function<bool()> & write) override {
#if defined(SUZU_HAS_AI)
        suzu::addons::update_cold_word_file(core_->user_data_dir, write);
#else
        (void)write();
#endif
    }

private:
    SuzuCore * core_;
};

SuzuStatus status_of(sy::FolderSync::Status s) {
    using S = sy::FolderSync::Status;
    switch (s) {
        case S::Ok: return SUZU_OK;
        case S::Busy: return SUZU_E_NOT_READY;
        case S::Invalid: return SUZU_E_VALIDATION;
        case S::NotJoined:
        case S::Moved: return SUZU_E_NOT_FOUND;
        case S::Already: return SUZU_E_INVALID_ARGUMENT;
        case S::Failed: return SUZU_E_IO;
    }
    return SUZU_E_INTERNAL;
}

template <class F> SuzuStatus guard(F && f) {
    try {
        return f();
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

SuzuStatus give(const std::string & s, char ** out) { return (*out = json::dup(s)) ? SUZU_OK : SUZU_E_INTERNAL; }

}  // namespace

void suzu::input::sync::open_offline(SuzuSync * s, SuzuCore * core, const HelloInfo & me, FolderSync::Emit emit) {
    KeyPair id;
    const std::string device = Store(core->user_data_dir).identity(&id) ? device_id_of(id.pub) : std::string();
    wipe(id.secret.data(), id.secret.size());
    s->folder_host = std::make_unique<DesktopFolderHost>(core);
    s->folder = std::make_unique<FolderSync>(core->user_data_dir, std::string(), FolderDevice{device, me.name, me.platform}, *s->folder_host,
                                             s->gate, std::move(emit));
}

extern "C" SuzuStatus suzu_sync_offline_create(SuzuSync * sync) {
    if (!sync) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] { return status_of(sync->folder->create()); });
}

extern "C" SuzuStatus suzu_sync_offline_join(SuzuSync * sync, const char * code) {
    if (!sync || !code) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] { return status_of(sync->folder->join(code)); });
}

extern "C" SuzuStatus suzu_sync_offline_leave(SuzuSync * sync) {
    if (!sync) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] { return status_of(sync->folder->leave()); });
}

extern "C" SuzuStatus suzu_sync_offline_code(SuzuSync * sync, char ** out_code) {
    if (out_code) *out_code = nullptr;
    if (!sync || !out_code) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        const std::string code = sync->folder->code();
        return code.empty() ? SUZU_E_NOT_FOUND : give(sy::display_space_code(code), out_code);
    });
}

extern "C" SuzuStatus suzu_sync_offline_status_json(SuzuSync * sync, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!sync || !out_json) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] { return give(sync->folder->status_json(), out_json); });
}

extern "C" SuzuStatus suzu_sync_offline_set(SuzuSync * sync, const char * parts_json) {
    if (!sync || !parts_json) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] { return status_of(sync->folder->set_parts(parts_json)); });
}

extern "C" SuzuStatus suzu_sync_offline_begin(SuzuSync * sync, const char * task_json, char ** out_plan_json) {
    if (out_plan_json) *out_plan_json = nullptr;
    if (!sync || !task_json || !out_plan_json) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        sy::Task task;
        sy::Plan plan;
        if (!sy::from_json(task_json, &task)) return SUZU_E_VALIDATION;
        const auto s = sync->folder->begin(task, &plan);
        return s == sy::FolderSync::Status::Ok ? give(sy::to_json(plan), out_plan_json) : status_of(s);
    });
}

extern "C" SuzuStatus suzu_sync_offline_advance(SuzuSync * sync, uint64_t run, const char * report_json) {
    if (!sync || !report_json) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        sy::Report report;
        if (!sy::from_json(report_json, &report)) return SUZU_E_VALIDATION;
        return status_of(sync->folder->start_advance(run, report));
    });
}

extern "C" SuzuStatus suzu_sync_offline_end(SuzuSync * sync, uint64_t run, const char * error) {
    if (!sync || !error) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        sync->folder->end(run, error);
        return SUZU_OK;
    });
}

extern "C" SuzuStatus suzu_sync_offline_invite(SuzuSync * sync, const char * service, const char * address, const char * account,
                                               char ** out_text) {
    if (out_text) *out_text = nullptr;
    if (!sync || !service || !address || !account || !out_text) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        const std::string code = sync->folder->code();
        if (code.empty()) return SUZU_E_NOT_FOUND;
        const std::string text = sy::encode_invite({service, address, account, code});
        return text.empty() ? SUZU_E_VALIDATION : give(text, out_text);
    });
}

extern "C" SuzuStatus suzu_sync_offline_parse_invite(const char * text, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!text || !out_json) return SUZU_E_INVALID_ARGUMENT;
    return guard([&] {
        sy::Invite v;
        if (!sy::parse_invite(text, &v) && !sy::normalize_space_code(text, &v.code)) return SUZU_E_VALIDATION;
        return give("{\"service\":" + json::quote(v.service) + ",\"address\":" + json::quote(v.address) + ",\"account\":" +
                        json::quote(v.account) + ",\"code\":" + json::quote(sy::display_space_code(v.code)) + "}", out_json);
    });
}
