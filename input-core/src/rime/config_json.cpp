// Rime 配置节点转 JSON，供 suzu_core_config_get_json 使用。
#if defined(SUZU_HAS_RIME)

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// json_lite.h 要在 rime_api.h 之前：rime_api.h 把 Bool 定义成宏
#include "util/json_lite.h"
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

}  // namespace suzu::input

#endif  // SUZU_HAS_RIME
