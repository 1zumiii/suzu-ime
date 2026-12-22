// 前端读配置的两个接口，结果与旧引擎的 rime/config_json.cpp 相同。
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "config/loader.h"
#include "hollow/backend.h"
#include "logic/shared.h"
#include "session/flat_config.h"
#include "util/json_lite.h"
#include "api/core_internal.h"
#include "rime/rime_state.h"

namespace suzu::input::hollow {

namespace {

// 区分字面布尔、整数、浮点与字符串，"0"、"1" 不当成布尔
std::string scalar(const std::string & s) {
    if (s == "true" || s == "True") return "true";
    if (s == "false" || s == "False") return "false";
    char * end = nullptr;
    const long long i = std::strtoll(s.c_str(), &end, 10);
    if (!s.empty() && *end == '\0' && i >= INT32_MIN && i <= INT32_MAX) return std::to_string(i);
    const double d = std::strtod(s.c_str(), &end);
    if (!s.empty() && *end == '\0' && std::isfinite(d)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.15g", d);
        return buf;
    }
    return json::quote(s);
}

bool node(const session::FlatConfig & c, const std::string & key, std::string & out, int depth) {
    const auto keys = depth > 32 ? std::vector<std::string>() : c.get_keys(key);
    if (keys.empty()) {
        const auto v = c.get_string(key);
        if (v) out += scalar(*v);
        return v.has_value();
    }
    const bool list = keys[0].size() > 1 && keys[0][0] == '@';
    out += list ? '[' : '{';
    for (size_t i = 0; i < keys.size(); i++) {
        if (i) out += ',';
        if (!list) out += json::quote(keys[i] == "slash" ? "/" : keys[i]) + ":";
        if (!node(c, key.empty() ? keys[i] : key + "/" + keys[i], out, depth + 1)) out += "null";
    }
    out += list ? ']' : '}';
    return true;
}

}  // namespace

SuzuStatus config_json(RimeCoreState * st, const std::string & config_id, const std::string & key, std::string * out) {
    auto c = schema_config(st, config_id);
    if (!c) {
        config::Loader loader({st->core->user_data_dir, st->core->shared_data_dir});
        std::string err;
        const auto flat = loader.flat(config_id, &err);
        if (!flat) return SUZU_E_NOT_FOUND;
        c = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(*flat));
    }
    return node(*c, key, *out, 0) ? SUZU_OK : SUZU_E_NOT_FOUND;
}

SuzuStatus schema_list(RimeCoreState * st, std::string * out) {
    config::Loader loader({st->core->user_data_dir, st->core->shared_data_dir});
    std::string err;
    *out = "[";
    if (const auto flat = loader.flat("default", &err)) {
        const auto base = session::FlatConfig::parse(*flat);
        for (int i = 0;; i++) {
            const auto id = base.get_string("schema_list/@" + std::to_string(i) + "/schema");
            if (!id) break;
            const auto schema = loader.flat(*id + ".schema", &err);
            if (!schema) continue;
            const auto name = session::FlatConfig::parse(*schema).get_string("schema/name").value_or(*id);
            if (out->size() > 1) *out += ',';
            *out += "{\"id\":" + json::quote(*id) + ",\"name\":" + json::quote(name) + "}";
        }
    }
    *out += ']';
    return SUZU_OK;
}

SuzuStatus config_get(RimeCoreState * st, const std::string & id, const std::string & key, char ** out_json) {
    *out_json = nullptr;
    std::string text;
    SuzuStatus r = SUZU_OK;
    const std::string & ud = st->core->user_data_dir;
    const auto over = !key.empty() && !ud.empty() && id == "rime_ice.schema" ? logic::shared().overrides.get_json(ud, key) : std::nullopt;
    if (over) text = *over;
    else r = config_json(st, id, key, &text);
    if (r != SUZU_OK) return r;
    *out_json = json::dup(text);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

}  // namespace suzu::input::hollow
