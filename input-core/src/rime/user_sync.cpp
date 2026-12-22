#if defined(SUZU_HAS_RIME)
#if defined(SUZU_NATIVE_PIPELINE)
#include "hollow/backend.h"
#include "native/rime_cxx.h"
#endif
#include "rime/rime_state.h"

namespace suzu::input {

// 部署、同步前：放掉误删词查询挂起的词库句柄，清掉扫描缓存（维护会改词库）。已持有 rime_mu
void release_deleted_words_state_locked(RimeCoreState * state) {
#if defined(SUZU_NATIVE_PIPELINE)
    native::release_idle_user_dict_handles(/*force=*/true);
    std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
    state->deleted_cache.clear();
#else
    (void)state;
#endif
}

// 持有 rime_mu。原生候选查询缓存的 script_translator 也持有用户词库，
// 必须在 Rime 销毁引擎前释放。旧 id 可能被新会话复用，一并作废。
void cleanup_sessions_locked(RimeCoreState * state, RimeApi * api) {
    decltype(state->sessions) sessions;
    {
        std::lock_guard<std::mutex> lock(state->sessions_mu);
        sessions.swap(state->sessions);
    }
    for (auto & entry : sessions) {
        auto * ss = entry.second;
#if defined(SUZU_NATIVE_PIPELINE)
        ss->native.reset();
        ss->native_checked = false;
#endif
        ss->rime_id = 0;
        ss->restore_options = true;
    }
    api->cleanup_all_sessions();
}

SuzuStatus rime_core_sync_user_data(RimeCoreState * state, std::shared_ptr<UserSyncResult> result) {
    if (!state) return SUZU_E_INVALID_ARGUMENT;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(state)) return hollow::start_sync(state, std::move(result));
#endif
    RimeApi * api = rime_get_api();
    if (!api) return SUZU_E_INTERNAL;

    struct AbortScanGuard {
        std::atomic<int> & refs;
        explicit AbortScanGuard(std::atomic<int> & r) : refs(r) { refs.fetch_add(1, std::memory_order_release); }
        ~AbortScanGuard() { refs.fetch_sub(1, std::memory_order_release); }
    } abort_scan(state->deleted_scan_abort_refs);
    std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;
    release_deleted_words_state_locked(state);
    cleanup_sessions_locked(state, api);
    if (!result) {
        result = std::make_shared<UserSyncResult>();
        result->manual = true;
    }
    std::atomic_store(&state->user_sync, result);
    if (api->sync_user_data()) return SUZU_OK;
    std::atomic_store(&state->user_sync, std::shared_ptr<UserSyncResult>{});
    return SUZU_E_INTERNAL;
}

void rime_core_settings_changed(RimeCoreState * state) {
#if defined(SUZU_NATIVE_PIPELINE)
    if (state && state->hollow) hollow::settings_changed(state);
#else
    (void)state;
#endif
}

bool rime_core_is_maintaining(RimeCoreState * state) {
    if (!state) return false;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(state)) return hollow::preparing(state) || hollow::syncing(state);
#endif
    RimeApi * api = rime_get_api();
    if (!api) return false;
    // 与 deploy/sync 启动维护线程串行，避免读到正在赋值的维护状态。
    std::lock_guard<std::mutex> lock(state->rime_mu);
    return api->is_maintenance_mode() != False;
}

}  // namespace suzu::input
#endif
