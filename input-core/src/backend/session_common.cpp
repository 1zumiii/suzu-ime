// 引擎后端的几件小事：AI 状态、超时补刷的登记。
#include <chrono>

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"
#endif
#include "api/core_internal.h"
#include "backend/core_state.h"

namespace suzu::input {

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

namespace {

// 超时补刷的时限与次数：最后一键之后这么久内、每键至多刷新这么多次。时限过后用户可能已在看候选，不再换顺序
constexpr int64_t kRefreshWindowMs = 400;
constexpr int kRefreshMax = 3;

int64_t ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

// 按键之后登记（或清除）可刷新的组合。调用方已持有 rime_mu
void note_refreshable_locked(RimeCoreState * st, const SuzuSession * owner, bool composing, bool unranked) {
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (!composing) {
        st->refresh_owner = nullptr;
        return;
    }
    st->refresh_owner = owner;
    st->refresh_token = st->refresh_token >= 0x7fffffff ? 1 : st->refresh_token + 1;
    st->refresh_key_time = std::chrono::steady_clock::now();
    st->refresh_count = 0;
    st->refresh_posted = unranked;
}

void refresh_after_locked(RimeCoreState * st, std::chrono::milliseconds delay) {
    if (!st->core || !st->core->events) return;
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (!st->refresh_owner) return;
    st->refresh_key_time = std::chrono::steady_clock::now() + delay;   // 补刷的时限从通知时算起
    st->core->events->post_later(delay, SUZU_EVENT_CANDIDATES_STALE, std::to_string(st->refresh_token));
}

// 认领一次补刷。令牌过期、超出时限或次数时返回 false
bool claim_refresh_locked(RimeCoreState * st, const SuzuSession * owner, int32_t token) {
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (!st->refresh_owner || st->refresh_owner != owner || token != st->refresh_token ||
        st->refresh_count >= kRefreshMax || ms_since(st->refresh_key_time) > kRefreshWindowMs)
        return false;
    st->refresh_count++;
    st->refresh_posted = false;
    return true;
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

void RimeCoreStateDeleter::operator()(RimeCoreState * p) const { delete p; }
void RimeSessionStateDeleter::operator()(RimeSessionState * p) const { delete p; }

}  // namespace suzu::input
