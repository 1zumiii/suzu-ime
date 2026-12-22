// 用户词库误删词（次数为负的词条）的查询与精确恢复，供设置页的“小黑屋”使用。
#if defined(SUZU_HAS_RIME) || defined(SUZU_NATIVE_PIPELINE)

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// 业务层头文件与 json_lite.h 要在 rime_api.h 之前：rime_api.h 把 Bool 定义成宏
#include "util/json_lite.h"
#if defined(SUZU_NATIVE_PIPELINE)
#include "addons/cold_word_drop.h"
#include "hollow/backend.h"
#if defined(SUZU_HAS_RIME)
#include "native/rime_cxx.h"
#endif
#endif
#include "api/core_internal.h"
#include "rime/rime_state.h"

namespace suzu::input {

#if defined(SUZU_HAS_RIME)
namespace {
[[maybe_unused]] RimeApi * rime() { return rime_get_api(); }
}  // namespace
#endif

#if defined(SUZU_NATIVE_PIPELINE)
namespace {

std::string ascii_lower_collapse_spaces(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    bool in_space = true;
    for (unsigned char c : s) {
        if (c <= ' ') {
            if (!in_space) {
                out.push_back(' ');
                in_space = true;
            }
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
            in_space = false;
        } else {
            out.push_back(static_cast<char>(c));
            in_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string ascii_lower_compact(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c <= ' ') continue;
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string trim_spaces(const std::string & s) {
    size_t a = 0;
    while (a < s.size() && static_cast<unsigned char>(s[a]) <= ' ') ++a;
    size_t b = s.size();
    while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') --b;
    return s.substr(a, b - a);
}

#if defined(SUZU_HAS_RIME)
std::vector<std::string> discover_user_dicts(const std::string & user_data_dir) {
    std::vector<std::string> dicts;
    if (user_data_dir.empty()) return dicts;
    std::error_code ec;
    const auto root = std::filesystem::u8path(user_data_dir);
    if (!std::filesystem::is_directory(root, ec) || ec) return dicts;
    constexpr const char * kSuffix = ".userdb";
    constexpr size_t kSuffixLen = 7;
    for (const auto & entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) continue;
        const std::string fname = entry.path().filename().u8string();
        if (fname.size() <= kSuffixLen || fname[0] == '.') continue;
        if (fname.compare(fname.size() - kSuffixLen, kSuffixLen, kSuffix) != 0) continue;
        const std::string name = fname.substr(0, fname.size() - kSuffixLen);
        if (name.empty() || name[0] == '.') continue;
        dicts.push_back(name);
    }
    std::sort(dicts.begin(), dicts.end());
    dicts.erase(std::unique(dicts.begin(), dicts.end()), dicts.end());
    return dicts;
}
#endif

// 命中优先级：0=精确匹配，1=前缀匹配，2=子串匹配，-1=不匹配
int match_deleted_entry(const RimeCoreState::DeletedWordCacheItem & e,
                        const std::string & q_trim,
                        const std::string & q_lower,
                        const std::string & q_compact) {
    if (q_trim.empty()) return 0;

    const std::string text_lower = ascii_lower_collapse_spaces(e.text);
    const std::string code_lower = ascii_lower_collapse_spaces(e.code);
    const std::string code_compact = ascii_lower_compact(e.code);

    if (e.text == q_trim || text_lower == q_lower ||
        code_lower == q_lower || (!q_compact.empty() && code_compact == q_compact)) {
        return 0;
    }
    if (e.text.rfind(q_trim, 0) == 0 || text_lower.rfind(q_lower, 0) == 0 ||
        code_lower.rfind(q_lower, 0) == 0 ||
        (!q_compact.empty() && code_compact.rfind(q_compact, 0) == 0)) {
        return 1;
    }
    if (e.text.find(q_trim) != std::string::npos || text_lower.find(q_lower) != std::string::npos ||
        code_lower.find(q_lower) != std::string::npos ||
        (!q_compact.empty() && code_compact.find(q_compact) != std::string::npos)) {
        return 2;
    }
    return -1;
}

#if defined(SUZU_HAS_RIME)
RimeCoreState::DeletedDictCache to_cache_entry(const native::DeletedDictScan & s) {
    RimeCoreState::DeletedDictCache c;
    c.dict = s.dict;
    c.tick = s.tick;
    c.readonly = s.readonly;
    c.readable = s.readable;
    c.entries.reserve(s.entries.size());
    for (const auto & e : s.entries) {
        c.entries.push_back({e.dict, e.code, e.raw_code, e.text});
    }
    return c;
}
#endif

}  // namespace

SuzuStatus rime_core_deleted_words_list_json(RimeCoreState * state, const char * query,
                                             int32_t offset, int32_t limit, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!state || !state->core || !out_json) return SUZU_E_INVALID_ARGUMENT;
#if defined(SUZU_HAS_RIME)
    if (!hollow_active(state) && rime_core_is_maintaining(state)) return SUZU_E_NOT_READY;
#endif

    const int32_t safe_offset = offset < 0 ? 0 : offset;
    const int32_t safe_limit = limit <= 0 ? 200 : (limit > 1000 ? 1000 : limit);
    const std::string user_dir = state->core->user_data_dir;
    // 1. 仅在词库 /tick 变化或首次扫描时扫盘，扫描按批持 rime_mu；搜索与翻页零扫描。
    // deleted_scan_mu 贯穿整个扫描，部署、同步和关闭前先等它，避免维护期间仍握着词库
    std::vector<RimeCoreState::DeletedDictCache> snapshots;
    if (state->hollow) {
        for (auto & d : hollow::deleted_words(state)) {
            RimeCoreState::DeletedDictCache c;
            c.dict = d.name;
            c.readable = true;
            for (auto & w : d.words) c.entries.push_back({w.dict, w.code, w.raw_code, w.text});
            snapshots.push_back(std::move(c));
        }
    }
#if defined(SUZU_HAS_RIME)
    if (!state->hollow) {
        const std::vector<std::string> dict_names = discover_user_dicts(user_dir);
        std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
        std::unordered_map<std::string, RimeCoreState::DeletedDictCache> prev_cache;
        {
            std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
            prev_cache = state->deleted_cache;
        }
        std::unordered_map<std::string, RimeCoreState::DeletedDictCache> next_cache;
        auto maintaining = [state] {
            RimeApi * api = rime();
            return state->deleted_scan_abort_refs.load(std::memory_order_acquire) > 0 ||
                   (api && api->is_maintenance_mode() != False);
        };
        for (const std::string & dict : dict_names) {
            native::UserDictPeek peek;
            {
                std::lock_guard<std::mutex> rlk(state->rime_mu);
                if (maintaining()) return SUZU_E_NOT_READY;
                native::release_idle_user_dict_handles(/*force=*/false);
                peek = native::peek_user_dict(user_dir, dict);
            }
            if (!peek.exists) continue;
            // 已加载的词库按 tick 判断是否变化；未加载的词库只有本进程的恢复、部署或同步会改它，
            // 这些路径都会清缓存，所以有缓存就直接用，不为查询重新打开 LevelDB
            auto it = prev_cache.find(dict);
            const bool reuse = it != prev_cache.end() && it->second.readable &&
                               (!peek.loaded || (it->second.tick == peek.tick && it->second.readonly == peek.readonly));
            if (reuse) {
                snapshots.push_back(it->second);
                next_cache[dict] = it->second;
                continue;
            }
            auto raw = native::scan_deleted_words_in_dict(user_dir, dict, state->rime_mu, maintaining);
            if (raw.aborted) return SUZU_E_NOT_READY;
            auto scanned = to_cache_entry(raw);
            snapshots.push_back(scanned);
            if (!scanned.tick.empty()) next_cache[dict] = std::move(scanned);
        }
        {
            std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
            state->deleted_cache = std::move(next_cache);
        }
    }
#endif

    // 1.5 合并 Ctrl+D 强制删词（suzu/cold_word_drop.tsv 中的 drop 行，不含 hide/reduce/pin）
    {
        constexpr const char * kColdDropDict = "强制删词";
        constexpr const char * kColdDropRawCode = "__cold_drop__";
        const auto dropped = suzu::addons::list_cold_dropped_words(user_dir);
        if (!dropped.empty()) {
            RimeCoreState::DeletedDictCache cold;
            cold.dict = kColdDropDict;
            cold.readonly = false;
            cold.readable = true;
            cold.entries.reserve(dropped.size());
            for (const std::string & word : dropped) {
                cold.entries.push_back({kColdDropDict, "全局屏蔽", kColdDropRawCode, word});
            }
            snapshots.push_back(std::move(cold));
        }
    }

    // 2. 在锁外完成搜索过滤、排序、分页和 JSON 序列化
    const std::string q_raw = query ? std::string(query) : std::string();
    const std::string q_trim = trim_spaces(q_raw);
    const std::string q_lower = ascii_lower_collapse_spaces(q_trim);
    const std::string q_compact = ascii_lower_compact(q_trim);

    struct RankedItem {
        int rank = 0;
        const RimeCoreState::DeletedWordCacheItem * entry = nullptr;
        bool readonly = false;
    };
    std::vector<RankedItem> matched;
    size_t all_total = 0;
    bool any_readonly = false;
    bool any_writable = false;

    for (const auto & s : snapshots) {
        if (s.readonly || !s.readable) any_readonly = true;
        else any_writable = true;
        all_total += s.entries.size();
        for (const auto & e : s.entries) {
            const int r = match_deleted_entry(e, q_trim, q_lower, q_compact);
            if (r >= 0) {
                matched.push_back({r, &e, s.readonly || !s.readable});
            }
        }
    }

    std::sort(matched.begin(), matched.end(), [](const RankedItem & a, const RankedItem & b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        if (a.entry->dict != b.entry->dict) return a.entry->dict < b.entry->dict;
        if (a.entry->code != b.entry->code) return a.entry->code < b.entry->code;
        return a.entry->text < b.entry->text;
    });

    const size_t total = matched.size();
    const size_t start = static_cast<size_t>(safe_offset) < total ? static_cast<size_t>(safe_offset) : total;
    const size_t end = std::min(total, start + static_cast<size_t>(safe_limit));
    const bool all_readonly = !snapshots.empty() && any_readonly && !any_writable;

    std::string out;
    out.reserve(256 + (end - start) * 96);
    out += "{\"entries\":[";
    for (size_t i = start; i < end; ++i) {
        if (i > start) out += ',';
        const auto & e = *matched[i].entry;
        out += "{\"dict\":";
        out += json::quote(e.dict);
        out += ",\"code\":";
        out += json::quote(e.code);
        out += ",\"raw_code\":";
        out += json::quote(e.raw_code);
        out += ",\"text\":";
        out += json::quote(e.text);
        out += ",\"readonly\":";
        out += matched[i].readonly ? "true" : "false";
        out += '}';
    }
    out += "],\"total\":";
    out += std::to_string(total);
    out += ",\"all_total\":";
    out += std::to_string(all_total);
    out += ",\"offset\":";
    out += std::to_string(safe_offset);
    out += ",\"limit\":";
    out += std::to_string(safe_limit);
    out += ",\"readonly\":";
    out += all_readonly ? "true" : "false";
    out += ",\"any_readonly\":";
    out += any_readonly ? "true" : "false";
    out += ",\"dicts\":[";
    for (size_t i = 0; i < snapshots.size(); ++i) {
        if (i > 0) out += ',';
        const auto & s = snapshots[i];
        out += "{\"name\":";
        out += json::quote(s.dict);
        out += ",\"readonly\":";
        out += (s.readonly || !s.readable) ? "true" : "false";
        out += ",\"readable\":";
        out += s.readable ? "true" : "false";
        out += ",\"deleted_count\":";
        out += std::to_string(s.entries.size());
        out += '}';
    }
    out += "]}";

    *out_json = json::dup(out);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState * state, const char * dict_name,
                                               const char * raw_code, const char * text, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!state || !state->core || !dict_name || dict_name[0] == '\0' ||
        !raw_code || raw_code[0] == '\0' || !text || text[0] == '\0') {
        return SUZU_E_INVALID_ARGUMENT;
    }

    // Ctrl+D 强制删词（suzu/cold_word_drop.tsv 的 drop 行）：直接从进程内共享存储移除并原子写盘，立即热生效
    if (std::strcmp(dict_name, "强制删词") == 0 && std::strcmp(raw_code, "__cold_drop__") == 0) {
        const auto cr = suzu::addons::restore_cold_dropped_word(state->core->user_data_dir, text);
        if (cr == suzu::addons::ColdDropRestoreStatus::IoError) {
            if (out_json) {
                *out_json = json::dup("{\"restored\":false,\"readonly\":false,\"error\":\"写入强制删词表失败，已保留原记录\"}");
            }
            return SUZU_E_IO;
        }
        if (out_json) {
            std::string j = "{\"restored\":true,\"already_restored\":";
            j += (cr == suzu::addons::ColdDropRestoreStatus::AlreadyRestored) ? "true" : "false";
            j += ",\"dict\":\"强制删词\",\"code\":\"全局屏蔽\",\"text\":";
            j += json::quote(text);
            j += '}';
            *out_json = json::dup(j);
            if (!*out_json) return SUZU_E_INTERNAL;
        }
        return SUZU_OK;
    }

    if (state->hollow) {
        std::string code;
        const SuzuStatus st = hollow::restore_word(state, dict_name, raw_code, text, &code);
        if (st == SUZU_E_NOT_READY || !out_json) return st;
        *out_json = json::dup(st == SUZU_OK ? "{\"restored\":true,\"dict\":" + json::quote(dict_name) + ",\"code\":" + json::quote(code) +
                                                  ",\"text\":" + json::quote(text) + "}"
                                            : std::string("{\"restored\":false,\"readonly\":false,\"error\":\"未找到该词条记录\"}"));
        return *out_json ? st : SUZU_E_INTERNAL;
    }

#if !defined(SUZU_HAS_RIME)
    return SUZU_E_NOT_READY;
#else
    if (rime_core_is_maintaining(state)) return SUZU_E_NOT_READY;

    // 扫描发布快照与恢复失效必须串行，否则未加载的词库可能永久复用旧列表。
    std::lock_guard<std::mutex> scan_lk(state->deleted_scan_mu);
    native::RestoreWordResult r;
    {
        std::lock_guard<std::mutex> rlk(state->rime_mu);
        RimeApi * api = rime();
        if (api && api->is_maintenance_mode() != False) return SUZU_E_NOT_READY;
        native::release_idle_user_dict_handles(/*force=*/false);
        r = native::restore_deleted_word(state->core->user_data_dir, dict_name, raw_code, text);
    }

    // 使对应词库的扫描缓存失效，确保紧接着重查立刻反映最新状态
    {
        std::lock_guard<std::mutex> lk(state->deleted_cache_mu);
        state->deleted_cache.erase(dict_name);
    }

    auto make_err = [&](bool readonly, const std::string & msg) {
        if (!out_json) return;
        std::string j = "{\"restored\":false,\"readonly\":";
        j += readonly ? "true" : "false";
        j += ",\"error\":";
        j += json::quote(msg);
        j += '}';
        *out_json = json::dup(j);
    };

    switch (r.code) {
        case native::RestoreWordResult::Code::Ok:
        case native::RestoreWordResult::Code::AlreadyRestored: {
            if (out_json) {
                std::string j = "{\"restored\":true,\"already_restored\":";
                j += (r.code == native::RestoreWordResult::Code::AlreadyRestored) ? "true" : "false";
                j += ",\"dict\":";
                j += json::quote(dict_name);
                j += ",\"code\":";
                j += json::quote(r.normalized_code);
                j += ",\"text\":";
                j += json::quote(text);
                j += '}';
                *out_json = json::dup(j);
                if (!*out_json) return SUZU_E_INTERNAL;
            }
            return SUZU_OK;
        }
        case native::RestoreWordResult::Code::NotFound:
            make_err(false, r.error.empty() ? "未找到该词条记录" : r.error);
            return SUZU_E_NOT_FOUND;
        case native::RestoreWordResult::Code::ReadOnly:
            make_err(true, r.error.empty() ? "用户词库为只读，无法恢复" : r.error);
            return SUZU_E_IO;
        case native::RestoreWordResult::Code::IoError:
        default:
            make_err(false, r.error.empty() ? "恢复词条失败" : r.error);
            return SUZU_E_IO;
    }
#endif
}
#else
SuzuStatus rime_core_deleted_words_list_json(RimeCoreState *, const char *, int32_t, int32_t, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_deleted_word_restore_json(RimeCoreState *, const char *, const char *, const char *,
                                               char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
#endif

}  // namespace suzu::input

#endif
