// 前端读配置与方案列表的接口：新引擎交给 hollow/config_api.cpp，旧引擎把 Rime 配置节点转成 JSON。
#if defined(SUZU_HAS_RIME)

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// json_lite.h 要在 rime_api.h 之前：rime_api.h 把 Bool 定义成宏
#include "util/json_lite.h"
#if defined(SUZU_HAS_AI)
#include "logic/shared.h"
#endif
#if defined(SUZU_NATIVE_PIPELINE)
#include "hollow/backend.h"
#endif
#include "api/core_internal.h"
#include "rime/rime_backend.h"
#include "rime/rime_state.h"

namespace suzu::input {

bool serialize_config_node(RimeApi * api, RimeConfig * cfg, const char * key, std::string & out, int depth) {
    if (depth > 32) return false;
    const char * k = (key && key[0] != '\0') ? key : "";

    // 1. Map
    RimeConfigIterator it{};
    if (api->config_begin_map(&it, cfg, k)) {
        out.push_back('{');
        bool first = true;
        while (api->config_next(&it)) {
            if (!first) out.push_back(',');
            first = false;
            out += json::quote(it.key ? it.key : "");
            out.push_back(':');
            std::string val;
            if (!it.path || !serialize_config_node(api, cfg, it.path, val, depth + 1)) {
                out += "null";
            } else {
                out += val;
            }
        }
        api->config_end(&it);
        out.push_back('}');
        return true;
    }

    // 2. List
    if (api->config_begin_list(&it, cfg, k)) {
        out.push_back('[');
        bool first = true;
        while (api->config_next(&it)) {
            if (!first) out.push_back(',');
            first = false;
            std::string val;
            if (!it.path || !serialize_config_node(api, cfg, it.path, val, depth + 1)) {
                out += "null";
            } else {
                out += val;
            }
        }
        api->config_end(&it);
        out.push_back(']');
        return true;
    }

    // 3. Scalar
    const char * raw = api->config_get_cstring(cfg, k);
    if (!raw) return false;

    // 区分字面布尔、整数、浮点与字符串，避免把 "0"/"1" 误判为布尔
    if (std::strcmp(raw, "true") == 0 || std::strcmp(raw, "True") == 0) {
        out += "true";
        return true;
    }
    if (std::strcmp(raw, "false") == 0 || std::strcmp(raw, "False") == 0) {
        out += "false";
        return true;
    }
    int iv = 0;
    if (api->config_get_int(cfg, k, &iv)) {
        // 确认整个字符串就是该整数（排除 "12abc" 或带小数点）
        char * end = nullptr;
        long long parsed = std::strtoll(raw, &end, 10);
        if (end && *end == '\0' && end != raw && parsed == static_cast<long long>(iv)) {
            out += std::to_string(iv);
            return true;
        }
    }
    double dv = 0.0;
    if (api->config_get_double(cfg, k, &dv) && std::isfinite(dv)) {
        char * end = nullptr;
        (void)std::strtod(raw, &end);
        if (end && *end == '\0' && end != raw) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", dv);
            out += buf;
            return true;
        }
    }
    out += json::quote(raw);
    return true;
}

SuzuStatus rime_core_config_get_json(RimeCoreState * state, const char * config_id, const char * key,
                                     char ** out_json) {
    if (!state || !config_id || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
#if defined(SUZU_HAS_AI)
    if (key && *key && state->core && !state->core->user_data_dir.empty() &&
        std::strcmp(config_id, "rime_ice.schema") == 0) {
        if (auto over = suzu::logic::shared().overrides.get_json(state->core->user_data_dir, key)) {
            *out_json = json::dup(*over);
            return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
        }
    }
#endif
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(state)) {
        std::string text;
        const SuzuStatus r = hollow::config_json(state, config_id, key ? key : "", &text);
        if (r == SUZU_OK) *out_json = json::dup(text);
        return r != SUZU_OK || *out_json ? r : SUZU_E_INTERNAL;
    }
#endif
    RimeApi * api = rime_get_api();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeConfig cfg{};
    if (!api->config_open(config_id, &cfg)) {
        return SUZU_E_NOT_FOUND;
    }
    std::string json;
    const bool ok = serialize_config_node(api, &cfg, key, json, 0);
    api->config_close(&cfg);
    if (!ok) return SUZU_E_NOT_FOUND;

    *out_json = json::dup(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_schema_list_json(RimeCoreState * state, char ** out_json) {
    if (!state || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
#if defined(SUZU_NATIVE_PIPELINE)
    if (hollow::active(state)) {
        std::string text;
        (void)hollow::schema_list(state, &text);
        *out_json = json::dup(text);
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    }
#endif
    RimeApi * api = rime_get_api();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeSchemaList list{};
    if (!api->get_schema_list(&list)) {
        *out_json = json::dup("[]");
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    }
    std::string json = "[";
    for (size_t i = 0; i < list.size; ++i) {
        if (i > 0) json.push_back(',');
        json += "{\"id\":";
        json += json::quote(list.list[i].schema_id ? list.list[i].schema_id : "");
        json += ",\"name\":";
        json += json::quote(list.list[i].name ? list.list[i].name : "");
        json.push_back('}');
    }
    json.push_back(']');
    api->free_schema_list(&list);

    *out_json = json::dup(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

}  // namespace suzu::input

#endif  // SUZU_HAS_RIME
