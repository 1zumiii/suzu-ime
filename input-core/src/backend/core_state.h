// 引擎后端的内部状态
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "backend/core_backend.h"
#include "backend/key_pace.h"
#include "backend/snapshot_builder.h"

struct SuzuCore;
struct SuzuSession;

namespace suzu::input {

namespace hollow {
struct Backend;
class Session;
}  // namespace hollow

struct RimeCoreState {
    std::shared_ptr<hollow::Backend> hollow;   // 见 hollow/backend.h
    SuzuCore * core = nullptr;
    std::mutex rime_mu;  // 串行化对引擎的全部调用
    bool has_global_ascii_mode = false;
    bool global_ascii_mode = false;
    bool has_global_ascii_punct = false;
    bool global_ascii_punct = false;

    // 超时补刷：最近一次留下组合的按键。模型结果超时、后台算完时据此通知前端重算候选（rime_core_on_late_result）
    std::mutex refresh_mu;
    const SuzuSession * refresh_owner = nullptr;   // nullptr = 没有可刷新的组合（组合已清空、上屏或用户已操作候选）
    int32_t refresh_token = 0;                     // 每次这样的按键递增，事件与刷新命令据此核对
    std::chrono::steady_clock::time_point refresh_key_time;
    int refresh_count = 0;                         // 本令牌已刷新的次数
    bool refresh_posted = false;                   // 本令牌已发出事件、还没刷新

    // 打得比模型快时先不等模型（见 KeyPace），由 rime_mu 保护
    KeyPace pace;
    int32_t key_late_ms = 0;                       // 前端报告的下一个按键晚到了多久
};

struct RimeSessionState {
    SuzuSession * owner = nullptr;
    std::shared_ptr<hollow::Session> hollow;
    std::vector<std::pair<std::string, bool>> hollow_options;   // 引擎换新时，这个输入框切换过的开关
    bool secure_saved_ai_valid = false;
    bool secure_saved_ai_rerank = true;
    bool secure_saved_no_log = false;
    // 最近一次激活或按键时的宿主应用与安全输入状态；会话被清掉后重建时据此补回选项
    std::string app_id;
    bool secure_input = false;
};

// session_common.cpp
// unranked：这一键不问模型。后台旧任务算完时不提前补刷，等手停下来
void note_refreshable_locked(RimeCoreState * st, const SuzuSession * owner, bool composing, bool unranked = false);
void refresh_after_locked(RimeCoreState * st, std::chrono::milliseconds delay);   // 过一会儿没有新的键就通知补刷
bool claim_refresh_locked(RimeCoreState * st, const SuzuSession * owner, int32_t token);

}  // namespace suzu::input
