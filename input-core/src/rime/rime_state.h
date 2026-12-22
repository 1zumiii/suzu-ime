// 引擎后端的内部状态，新旧引擎共用；SUZU_HAS_RIME 里的只有旧引擎用。
#pragma once

#if defined(SUZU_HAS_RIME) || defined(SUZU_NATIVE_PIPELINE)

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(SUZU_HAS_RIME)
#include <rime_api.h>
#endif

#include "rime/rime_backend.h"
#include "rime/snapshot_builder.h"
#if defined(SUZU_HAS_RIME) && defined(SUZU_NATIVE_PIPELINE)
#include "native/session.h"
#endif

struct SuzuCore;
struct SuzuSession;

namespace suzu::input {

namespace hollow {
struct Backend;
class Session;
}  // namespace hollow

struct RimeCoreState {
    std::shared_ptr<hollow::Backend> hollow;   // 不为空：会话由新引擎处理（hollow/backend.h）
    SuzuCore * core = nullptr;
    std::mutex rime_mu;  // 串行化对引擎的全部调用
    // 误删词扫描全程持有（先于 rime_mu）；部署、同步和关闭前先取它，等扫描放下词库句柄
    std::mutex deleted_scan_mu;
    // 部署或同步等待扫描让出锁时递增，扫描回调据此提前退出，避免核心线程干等扫描拖卡按键
    std::atomic<int> deleted_scan_abort_refs{0};

#if defined(SUZU_HAS_RIME)
    std::mutex sessions_mu;  // 保护会话映射，供通知回调快速查询
    std::unordered_map<RimeSessionId, RimeSessionState *> sessions;
#endif

    std::atomic<int> deploy_state{SUZU_DEPLOY_IDLE};
    std::shared_ptr<UserSyncResult> user_sync;
    std::string resolved_log_dir;
    bool has_global_ascii_mode = false;
    bool global_ascii_mode = false;
    bool has_global_ascii_punct = false;
    bool global_ascii_punct = false;

    // 候选异常诊断：最近按键的数字摘要（环形），出现异常时连同 Rime 状态写进 suzu_diag.txt（已持有 rime_mu）
    struct KeyDiag {
        int64_t wall_ms = 0;
        int64_t gap_ms = 0;        // 距本会话上一次按键
        uint32_t sid = 0;          // 会话序号（进程内递增）
        char key = '?';            // 按键类别，不记具体字母
        bool handled = false;
        bool last_page = false;
        uint16_t input_len = 0;
        int16_t page_no = 0, count = 0, page_size = 0, highlighted = 0;
        int32_t ai = 0;
    };
    // 超时补刷：最近一次留下组合的按键。模型结果超时、后台算完时据此通知前端重算候选（rime_core_on_late_result）
    std::mutex refresh_mu;
    const SuzuSession * refresh_owner = nullptr;   // nullptr = 没有可刷新的组合（组合已清空、上屏或用户已操作候选）
    int32_t refresh_token = 0;                     // 每次这样的按键递增，事件与刷新命令据此核对
    std::chrono::steady_clock::time_point refresh_key_time;
    int refresh_count = 0;                         // 本令牌已刷新的次数
    bool refresh_posted = false;                   // 本令牌已发出事件、还没刷新

    // 用户导入词库：部署后在单独的线程里验证新装的合并词库，通过才切换（dicts/user_dicts.h）
    std::mutex dicts_mu;
    std::thread dicts_thread;
    std::atomic<bool> dicts_busy{false};

    std::vector<KeyDiag> diag_ring;
    size_t diag_next = 0;
    uint32_t diag_sid_seq = 0;
    int64_t diag_last_dump_ms = 0;
    uint32_t diag_dumps = 0;

#if defined(SUZU_NATIVE_PIPELINE)
    // 已删除词条（commits < 0）按词库缓存，键为 dict_name。仅在词库 /tick 变化时重扫 LevelDB，
    // 搜索与翻页在锁外完成，大词库查询不阻塞输入。
    struct DeletedWordCacheItem {
        std::string dict;
        std::string code;
        std::string raw_code;
        std::string text;
    };
    struct DeletedDictCache {
        std::string dict;
        std::string tick;
        bool readonly = false;
        bool readable = false;
        std::vector<DeletedWordCacheItem> entries;
    };
    std::mutex deleted_cache_mu;
    std::unordered_map<std::string, DeletedDictCache> deleted_cache;
#endif
};

// 维护前清理，调用方持有 deleted_scan_mu 和 rime_mu。
void release_deleted_words_state_locked(RimeCoreState * state);
#if defined(SUZU_HAS_RIME)
// 会话由新引擎处理。两个引擎都编译进来时才需要区分
inline bool hollow_active(const RimeCoreState * st) { return st && st->hollow; }
void cleanup_sessions_locked(RimeCoreState * state, RimeApi * api);
#endif

struct RimeSessionState {
    SuzuSession * owner = nullptr;
    std::shared_ptr<hollow::Session> hollow;
    std::vector<std::pair<std::string, bool>> hollow_options;   // 引擎换新时，这个输入框切换过的开关
#if defined(SUZU_HAS_RIME)
    RimeSessionId rime_id = 0;
    bool restore_options = false;
#endif
    bool secure_saved_ai_valid = false;
    bool secure_saved_ai_rerank = true;
    bool secure_saved_no_log = false;
    // 最近一次激活或按键时的宿主应用与安全输入状态；会话被清掉后重建时据此补回选项
    std::string app_id;
    bool secure_input = false;
    uint32_t diag_sid = 0;
    int64_t diag_last_key_ms = 0;
    int64_t diag_created_ms = 0;
#if defined(SUZU_HAS_RIME) && defined(SUZU_NATIVE_PIPELINE)
    // 原生候选管线（ime-137）
    std::unique_ptr<native::NativeSession> native;
    std::string native_schema;
    bool native_checked = false;
#endif
};

// 新旧引擎共用（session_common.cpp）
void note_refreshable_locked(RimeCoreState * st, const SuzuSession * owner, bool composing);
bool claim_refresh_locked(RimeCoreState * st, const SuzuSession * owner, int32_t token);

#if defined(SUZU_HAS_RIME)
std::vector<std::pair<std::string, bool>> read_app_options(const RimeCoreState * st, RimeApi * api, const std::string & app_id);

// 按键后检查候选是否异常，异常时把最近按键摘要写进用户目录的 suzu_diag.txt（key_diagnostics.cpp）。
// 调用方已持有 rime_mu。
void diag_after_key_locked(RimeCoreState * st, RimeSessionState * ss, RimeApi * api, RimeSessionId id,
                           int32_t keycode, int32_t modifiers, bool handled, const SnapshotData & d);

// 把 Rime 配置节点序列化成 JSON，追加到 out（config_json.cpp）。key 为空时取根节点
bool serialize_config_node(RimeApi * api, RimeConfig * cfg, const char * key, std::string & out, int depth);
#endif

}  // namespace suzu::input

#endif
