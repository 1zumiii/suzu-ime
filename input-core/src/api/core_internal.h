// SuzuCore 与 SuzuSession 的内部结构体定义，供 c_api.cpp、rime_backend.cpp 与 T3 模块共享。
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "ai/ai_breaker.h"
#include "api/event_queue.h"
#include "rime/rime_backend.h"
#include "rime/snapshot_builder.h"
#include "suzu_core.h"

struct SuzuCore {
    std::string shared_data_dir;
    std::string user_data_dir;
    std::string log_dir;
    std::string state_dir;
    std::string app_name;
    std::string distribution_name;
    std::string distribution_code_name;
    std::string distribution_version;
    SuzuEventCallback event_callback = nullptr;
    void * event_user_data = nullptr;

    std::unique_ptr<suzu::input::EventQueue> events;
    std::unique_ptr<suzu::input::AiBreaker> breaker;
    suzu::input::RimeCoreStatePtr rime;
    std::atomic<uint64_t> swap_gen{0};   // 光标换词：每次请求或取消加一，进行中的旧请求见到不一致就放弃
    std::mutex swap_mu;                  // 光标换词：同一时刻只跑一个查询，排队的旧请求拿到锁后见代次已变直接返回
};

struct SuzuSession {
    SuzuCore * core = nullptr;
    uint64_t serial = 0;
    std::unique_ptr<suzu::input::SnapshotData> last;  // 上一份快照的内容，用于计算 changed
    bool secure_input = false;
    std::string app_id;

    // 宿主上文可由前端的后台线程推入，单独加锁
    std::mutex ctx_mu;
    uint64_t ctx_generation = 0;
    int32_t ctx_source = SUZU_CONTEXT_NONE;
    std::string ctx_text;

    suzu::input::RimeSessionStatePtr rime;
};

namespace suzu::input {
int32_t current_ai_state(const SuzuCore * core);   // SuzuAiState，含熔断与机器忙
}
