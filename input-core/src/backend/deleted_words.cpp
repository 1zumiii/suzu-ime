// 用户词库误删词（次数为负的词条）的查询与精确恢复，供设置页的“小黑屋”使用。

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "util/json_lite.h"
#include "addons/cold_word_drop.h"
#include "hollow/backend.h"
#include "api/core_internal.h"
#include "backend/core_state.h"

namespace suzu::input {

namespace {

struct DeletedWord {
    std::string dict, code, raw_code, text;
};
struct DeletedDict {
    std::string dict;
    bool readonly = false;
    bool readable = false;
    std::vector<DeletedWord> entries;
};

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

// 命中优先级：0=精确匹配，1=前缀匹配，2=子串匹配，-1=不匹配
int match_deleted_entry(const DeletedWord & e,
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

}  // namespace

SuzuStatus rime_core_deleted_words_list_json(RimeCoreState * state, const char * query,
                                             int32_t offset, int32_t limit, char ** out_json) {
    if (out_json) *out_json = nullptr;
    if (!state || !state->core || !out_json) return SUZU_E_INVALID_ARGUMENT;

    const int32_t safe_offset = offset < 0 ? 0 : offset;
    const int32_t safe_limit = limit <= 0 ? 200 : (limit > 1000 ? 1000 : limit);
    const std::string user_dir = state->core->user_data_dir;
    std::vector<DeletedDict> snapshots;
    if (state->hollow) {
        for (auto & d : hollow::deleted_words(state)) {
            DeletedDict c;
            c.dict = d.name;
            c.readable = true;
            for (auto & w : d.words) c.entries.push_back({w.dict, w.code, w.raw_code, w.text});
            snapshots.push_back(std::move(c));
        }
    }

    // 合并 Ctrl+D 强制删词（suzu/cold_word_drop.tsv 中的 drop 行，不含 hide/reduce/pin）
    {
        constexpr const char * kColdDropDict = "强制删词";
        constexpr const char * kColdDropRawCode = "__cold_drop__";
        const auto dropped = suzu::addons::list_cold_dropped_words(user_dir);
        if (!dropped.empty()) {
            DeletedDict cold;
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

    // 搜索过滤、排序、分页和 JSON 序列化
    const std::string q_raw = query ? std::string(query) : std::string();
    const std::string q_trim = trim_spaces(q_raw);
    const std::string q_lower = ascii_lower_collapse_spaces(q_trim);
    const std::string q_compact = ascii_lower_compact(q_trim);

    struct RankedItem {
        int rank = 0;
        const DeletedWord * entry = nullptr;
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
        bool already = false;
        const SuzuStatus st = hollow::restore_word(state, dict_name, raw_code, text, &code, &already);
        if (st == SUZU_E_NOT_READY || !out_json) return st;
        *out_json = json::dup(st == SUZU_OK ? std::string("{\"restored\":true,\"already_restored\":") + (already ? "true" : "false") + ",\"dict\":" + json::quote(dict_name) +
                                                  ",\"code\":" + json::quote(code) + ",\"text\":" + json::quote(text) + "}"
                              : st == SUZU_E_IO ? std::string("{\"restored\":false,\"readonly\":true,\"error\":\"用户词写不进磁盘，重启后会变回已删除\"}")
                                                : std::string("{\"restored\":false,\"readonly\":false,\"error\":\"未找到该词条记录\"}"));
        return *out_json ? st : SUZU_E_INTERNAL;
    }

    return SUZU_E_NOT_READY;
}

}  // namespace suzu::input
