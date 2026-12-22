// 新旧引擎共用的几件小事：位置换算、AI 状态、超时补刷的登记。
#include <chrono>
#include <filesystem>

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"
#endif
#include "api/core_internal.h"
#include "rime/rime_state.h"

namespace suzu::input {

int32_t utf8_byte_offset_to_utf16(const std::string & utf8, int byte_offset) {
    if (byte_offset <= 0 || utf8.empty()) return 0;
    const size_t limit =
        static_cast<size_t>(byte_offset) < utf8.size() ? static_cast<size_t>(byte_offset) : utf8.size();
    int32_t utf16 = 0;
    size_t i = 0;
    while (i < limit) {
        const unsigned char b = static_cast<unsigned char>(utf8[i]);
        if (b < 0x80) {
            i += 1;
            utf16 += 1;
        } else if ((b & 0xE0) == 0xC0) {
            i += (i + 2 <= utf8.size()) ? 2 : 1;
            utf16 += 1;
        } else if ((b & 0xF0) == 0xE0) {
            i += (i + 3 <= utf8.size()) ? 3 : 1;
            utf16 += 1;
        } else if ((b & 0xF8) == 0xF0) {
            if (i + 4 <= utf8.size()) {
                i += 4;
                utf16 += 2;  // 非 BMP 码点在 UTF-16 中占代理对（2 个码元）
            } else {
                i += 1;
                utf16 += 1;
            }
        } else {
            i += 1;
            utf16 += 1;
        }
    }
    return utf16;
}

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

#if defined(SUZU_HAS_RIME) || defined(SUZU_NATIVE_PIPELINE)

namespace {

// 超时补刷的时限与次数：最后一键之后这么久内、每键至多刷新这么多次。时限过后用户可能已在看候选，不再换顺序
constexpr int64_t kRefreshWindowMs = 400;
constexpr int kRefreshMax = 3;

int64_t ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

#if defined(SUZU_HAS_RIME)
// 配置文件在部署产物、用户目录或共享目录里是否存在。
// 文件不存在时 Rime 的 config_open 也读不到任何内容，却会每次写一条警告日志。
bool rime_config_file_exists(const RimeCoreState * st, const char * config_id) {
    if (!st || !st->core) return true;  // 拿不到目录时照旧交给 Rime
    const std::string name = std::string(config_id) + ".yaml";
    std::error_code ec;
    for (const std::string * dir : {&st->core->user_data_dir, &st->core->shared_data_dir}) {
        if (dir->empty()) continue;
        const auto base = std::filesystem::u8path(*dir);
        if (std::filesystem::exists(base / "build" / name, ec) || std::filesystem::exists(base / name, ec)) {
            return true;
        }
    }
    return false;
}
#endif

}  // namespace

// 按键之后登记（或清除）可刷新的组合。调用方已持有 rime_mu
void note_refreshable_locked(RimeCoreState * st, const SuzuSession * owner, bool composing) {
    std::lock_guard<std::mutex> lk(st->refresh_mu);
    if (!composing) {
        st->refresh_owner = nullptr;
        return;
    }
    st->refresh_owner = owner;
    st->refresh_token = st->refresh_token >= 0x7fffffff ? 1 : st->refresh_token + 1;
    st->refresh_key_time = std::chrono::steady_clock::now();
    st->refresh_count = 0;
    st->refresh_posted = false;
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

#if defined(SUZU_HAS_RIME)
// 读取 app_options/<app_id> 下的布尔选项（先查 suzu 配置；macOS 再回退 squirrel）
std::vector<std::pair<std::string, bool>> read_app_options(const RimeCoreState * st, RimeApi * api, const std::string & app_id) {
    std::vector<std::pair<std::string, bool>> out;
    if (!api || app_id.empty()) return out;
#if defined(_WIN32)
    const char * configs[] = {"suzu"};  // squirrel.yaml 是鼠须管的配置，Windows 上没有
#else
    const char * configs[] = {"suzu", "squirrel"};
#endif
    const std::string path = "app_options/" + app_id;
    for (const char * cid : configs) {
        if (!rime_config_file_exists(st, cid)) continue;
        RimeConfig cfg{};
        if (!api->config_open(cid, &cfg)) continue;
        RimeConfigIterator it{};
        if (api->config_begin_map(&it, &cfg, path.c_str())) {
            while (api->config_next(&it)) {
                Bool v = False;
                if (it.key && it.path && api->config_get_bool(&cfg, it.path, &v)) {
                    out.push_back({it.key, v != False});
                }
            }
            api->config_end(&it);
        }
        api->config_close(&cfg);
        if (!out.empty()) break;
    }
    return out;
}
#endif

void RimeCoreStateDeleter::operator()(RimeCoreState * p) const { delete p; }
void RimeSessionStateDeleter::operator()(RimeSessionState * p) const { delete p; }

#endif

}  // namespace suzu::input
