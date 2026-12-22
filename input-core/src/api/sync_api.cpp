// 设备同步的 C 接口（ime-201）：桌面端用 SuzuCore 的 Rime 与设置文件实现同步内容的读写。
#include <chrono>
#include <memory>
#include <thread>
#include <new>
#include <string>
#include <vector>

#include "api/core_internal.h"
#include "build_config.h"
#include "dicts/user_dicts.h"
#include "settings/settings.h"
#include "suzu_core.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/service.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"

#if defined(SUZU_HAS_AI)
#include "addons/cold_word_drop.h"
#include "logic/runtime_overrides.h"
#endif

namespace {

namespace sy = suzu::input::sync;
namespace st = suzu::input::settings;

class DesktopHost final : public sy::Host {
public:
    explicit DesktopHost(SuzuCore * core) : core_(core) {}

    bool export_userdb(std::string * snapshot, std::string * err) override {
        if (!rime_sync(err)) return false;
        const SuzuStatus s = sy::read_own_snapshot(core_->user_data_dir, suzu::input::dicts::main_dict(), snapshot);
        if (s == SUZU_E_NOT_FOUND) {   // 还没打过字，没有用户词典：只收不发
            snapshot->clear();
            return true;
        }
        if (s != SUZU_OK) {
            *err = "读不到本机词典快照";
            return false;
        }
        return true;
    }

    bool import_userdb(const std::string & peer_id, const std::string & snapshot, std::string * err) override {
        if (sy::stage_peer_snapshot(core_->user_data_dir, peer_id, suzu::input::dicts::main_dict(), snapshot, err) != SUZU_OK)
            return false;
        return rime_sync(err);
    }

    bool peer_snapshot(const std::string & peer_id, std::string * out) override {
        *out = sy::read_peer_snapshot(core_->user_data_dir, peer_id, suzu::input::dicts::main_dict());
        return true;
    }

    std::string export_config() override { return st::export_shared(core_->user_data_dir, st::kDesktop); }

    bool import_config(const std::string & config, std::string * applied, std::string * err) override {
        std::vector<std::string> keys;
        const SuzuStatus s = st::import_shared(core_->user_data_dir, config, st::kDesktop, &keys);
        if (s != SUZU_OK) {
            *err = "写不进设置";
            return false;
        }
        std::string o = "[";
        for (size_t i = 0; i < keys.size(); i++) o += (i ? "," : "") + suzu::input::json::quote(keys[i]);
        *applied = o + "]";
#if defined(SUZU_HAS_AI)
        if (!keys.empty()) suzu::logic::RuntimeOverrides::notify_changed();
#endif
        return true;
    }

    bool export_cold(std::string * out, std::string * err) override {
        return sy::export_cold_state(core_->user_data_dir, out, err);
    }

    bool import_cold(const std::string & data, std::string * err) override {
        bool ok = false;
#if defined(SUZU_HAS_AI)
        // 与删词、置顶共用文件锁：合并写盘期间快捷键改表不会用旧表覆盖，写完随即刷新共享表
        suzu::addons::update_cold_word_file(core_->user_data_dir, [&] {
            bool changed = false;
            ok = sy::merge_cold_state(core_->user_data_dir, data, &changed, err);
            return ok && changed;
        });
#else
        bool changed = false;
        ok = sy::merge_cold_state(core_->user_data_dir, data, &changed, err);
#endif
        return ok;
    }

    bool export_mapping(std::string * out, std::string * err) override {
        return sy::export_mapping(core_->user_data_dir, out, err);
    }

    bool import_mapping(const std::string & data, std::string * err) override {
        return sy::merge_mapping(core_->user_data_dir, data, err);
    }

    bool export_recent(std::string * out, std::string * err) override {
        return sy::export_recent_words(core_->user_data_dir, out, err);
    }

    bool import_recent(const std::string & data, std::string * err) override {
        bool changed = false;
        return sy::merge_recent_words(core_->user_data_dir, data, &changed, err);
    }

private:
    // Rime 的同步在维护线程上异步进行：发起后等它结束（快照写完、合并完）才返回
    bool rime_sync(std::string * err) {
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + minutes(5);
        SuzuStatus s;
        auto result = std::make_shared<suzu::input::UserSyncResult>();
        while ((s = suzu::input::rime_core_sync_user_data(core_->rime.get(), result)) == SUZU_E_NOT_READY &&
               steady_clock::now() < deadline)
            std::this_thread::sleep_for(milliseconds(200));   // 正在部署：等部署结束再同步
        if (s != SUZU_OK) {
            *err = s == SUZU_E_NOT_READY ? "输入法一直在部署" : "Rime 同步失败";
            return false;
        }
        while (suzu_core_is_maintaining(core_)) {
            if (steady_clock::now() >= deadline) {
                *err = "Rime 同步超时";
                return false;
            }
            std::this_thread::sleep_for(milliseconds(100));
        }
        if (result->status.load() != SUZU_OK) {
            *err = "Rime 未能完成用户词库同步，请检查日志";
            return false;
        }
        return true;
    }

    SuzuCore * core_;
};

}  // namespace

struct SuzuSyncLink {
    std::shared_ptr<sy::PacketStream> stream;
};

struct SuzuSync {
    std::unique_ptr<DesktopHost> host;
    std::unique_ptr<sy::Service> service;
};

extern "C" SuzuStatus suzu_sync_create(SuzuCore * core, const char * device_name, const char * platform,
                                       SuzuSyncCallback callback, void * user_data, SuzuSync ** out) {
    if (out) *out = nullptr;
    if (!core || !out) return SUZU_E_INVALID_ARGUMENT;
    try {
        auto s = std::make_unique<SuzuSync>();
        s->host = std::make_unique<DesktopHost>(core);
        sy::HelloInfo me{device_name ? device_name : "", platform ? platform : ""};
        auto emit = [callback, user_data](const std::string & event, const std::string & detail) {
            if (callback) callback(user_data, event.c_str(), detail.c_str());
        };
        s->service = std::make_unique<sy::Service>(core->user_data_dir, me, *s->host, emit);
        *out = s.release();
        return SUZU_OK;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" void suzu_sync_destroy(SuzuSync * sync) {
    if (!sync) return;
    sync->service.reset();
    delete sync;
}

extern "C" SuzuStatus suzu_sync_start(SuzuSync * sync, int32_t port, int32_t * out_port) {
    if (!sync || port < 0 || port > 65535) return SUZU_E_INVALID_ARGUMENT;
    int p = 0;
    std::string err;
    if (!sync->service->start(port, &p, &err)) return SUZU_E_IO;
    if (out_port) *out_port = p;
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_sync_identity_json(SuzuSync * sync, char ** out_json) {
    if (!sync || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = suzu::input::json::dup(sync->service->identity_json());
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_sync_peers_json(SuzuSync * sync, char ** out_json) {
    if (!sync || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = suzu::input::json::dup(sync->service->peers_json());
    return SUZU_OK;
}

extern "C" SuzuStatus suzu_sync_pair(SuzuSync * sync, const char * host, int32_t port, bool as_host) {
    if (!sync || !host || port <= 0 || port > 65535) return SUZU_E_INVALID_ARGUMENT;
    std::string err;
    return sync->service->pair(host, port, as_host, &err) ? SUZU_OK : SUZU_E_NOT_READY;
}

extern "C" SuzuStatus suzu_sync_pair_linked(SuzuSync * sync, const char * peer_id, bool as_host) {
    if (!sync || !peer_id) return SUZU_E_INVALID_ARGUMENT;
    std::string err;
    return sync->service->pair_linked(peer_id, as_host, &err) ? SUZU_OK : SUZU_E_NOT_FOUND;
}

extern "C" SuzuStatus suzu_sync_link_open(SuzuSync * sync, bool central, int32_t max_packet, SuzuSyncLinkSend send,
                                          SuzuSyncLinkClosed closed, void * user_data, SuzuSyncLink ** out) {
    if (out) *out = nullptr;
    if (!sync || !send || !closed || !out || max_packet < static_cast<int32_t>(sy::PacketStream::kMinPacket)) return SUZU_E_INVALID_ARGUMENT;
    try {
        auto link = std::make_unique<SuzuSyncLink>();
        link->stream = sync->service->open_link(
            central, static_cast<size_t>(max_packet),
            [send, user_data](const uint8_t * p, size_t n) { return send(user_data, p, static_cast<int32_t>(n)); },
            [closed, user_data](sy::LinkClose why) { closed(user_data, static_cast<int32_t>(why)); });
        if (!link->stream) return SUZU_E_NOT_READY;
        *out = link.release();
        return SUZU_OK;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
}

extern "C" void suzu_sync_link_start(SuzuSyncLink * link) {
    if (link) link->stream->start();
}

extern "C" void suzu_sync_link_packet(SuzuSyncLink * link, const uint8_t * data, int32_t size) {
    if (link && data && size > 0) link->stream->on_packet(data, static_cast<size_t>(size));
}

extern "C" void suzu_sync_link_ready(SuzuSyncLink * link) {
    if (link) link->stream->on_ready();
}

extern "C" void suzu_sync_link_close(SuzuSyncLink * link, bool link_down) {
    if (link) link->stream->close(link_down ? sy::LinkClose::Down : sy::LinkClose::Cancelled);
}

extern "C" void suzu_sync_link_free(SuzuSyncLink * link) { delete link; }

extern "C" SuzuStatus suzu_sync_confirm(SuzuSync * sync, const char * peer_id, bool accept) {
    if (!sync || !peer_id) return SUZU_E_INVALID_ARGUMENT;
    return sync->service->confirm(peer_id, accept) ? SUZU_OK : SUZU_E_NOT_FOUND;
}

extern "C" SuzuStatus suzu_sync_now(SuzuSync * sync, const char * peer_id, const char * host, int32_t port) {
    const bool stored = !host || !*host;   // 不给地址：用上次连通的地址
    if (!sync || !peer_id || (!stored && (port <= 0 || port > 65535))) return SUZU_E_INVALID_ARGUMENT;
    std::string err;
    return sync->service->sync_now(peer_id, stored ? "" : host, stored ? 0 : port, &err) ? SUZU_OK : SUZU_E_NOT_FOUND;
}

extern "C" SuzuStatus suzu_sync_set_peer(SuzuSync * sync, const char * peer_id, const char * prefs_json) {
    if (!sync || !peer_id || !prefs_json) return SUZU_E_INVALID_ARGUMENT;
    std::string err;
    return sync->service->set_peer(peer_id, prefs_json, &err) ? SUZU_OK : SUZU_E_VALIDATION;
}

extern "C" SuzuStatus suzu_sync_forget(SuzuSync * sync, const char * peer_id) {
    if (!sync || !peer_id) return SUZU_E_INVALID_ARGUMENT;
    return sync->service->forget(peer_id) ? SUZU_OK : SUZU_E_IO;
}
