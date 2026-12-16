// 设备同步用的共享设置导出与整份覆盖（ime-201），复用 settings 的公开读写接口。
#include "settings/settings.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "util/json_lite.h"

namespace suzu::input::settings {

namespace fs = std::filesystem;

namespace {

std::string format_value(const json::Value & v) {
    switch (v.kind) {
        case json::Value::Bool: return v.b ? "true" : "false";
        case json::Value::Number: return json::number(v.num);
        case json::Value::String: return json::quote(v.str);
        case json::Value::Null:
        case json::Value::Nested: return "null";
    }
    return "null";
}

std::string encode_object(const std::vector<std::pair<std::string, json::Value>> & kvs) {
    std::string o = "{";
    for (size_t i = 0; i < kvs.size(); i++) {
        if (i) o += ",";
        o += json::quote(kvs[i].first) + ":" + format_value(kvs[i].second);
    }
    return o + "}";
}

// 从 describe_json(p) 中提取本端支持且不跟设备走（非 device:true）的字段名集合
std::set<std::string> shared_field_keys(const Profile & p) {
    std::set<std::string> keys;
    const std::string desc = describe_json({}, p);
    size_t pos = 0;
    while (pos < desc.size()) {
        const size_t obj_start = desc.find('{', pos);
        if (obj_start == std::string::npos) break;
        // describe_json 中每个字段对象是一层扁平对象（内含可选字符串数组）
        int depth = 0;
        bool in_str = false;
        size_t i = obj_start;
        for (; i < desc.size(); i++) {
            const char c = desc[i];
            if (in_str) {
                if (c == '\\' && i + 1 < desc.size()) { i++; continue; }
                if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == '{') depth++;
                else if (c == '}') {
                    if (--depth == 0) break;
                }
            }
        }
        if (i >= desc.size()) break;
        const std::string obj = desc.substr(obj_start, i - obj_start + 1);
        pos = i + 1;

        std::vector<std::pair<std::string, json::Value>> kv;
        std::string err;
        if (!json::parse_flat_object(obj, &kv, &err)) continue;
        std::string key;
        bool is_device = false;
        for (const auto & e : kv) {
            if (e.first == "key" && e.second.kind == json::Value::String) key = e.second.str;
            else if (e.first == "device" && e.second.kind == json::Value::Bool) is_device = e.second.b;
        }
        if (!key.empty() && !is_device) keys.insert(std::move(key));
    }
    return keys;
}

}  // namespace

std::string export_shared(const std::string & user_data_dir, const Profile & p) {
    std::error_code ec;
    if (!fs::is_directory(fs::u8path(user_data_dir), ec)) return "{}";
    std::string raw;
    if (read_json(user_data_dir, &raw, p) != SUZU_OK) return "{}";
    std::vector<std::pair<std::string, json::Value>> kvs;
    std::string err;
    if (!json::parse_flat_object(raw, &kvs, &err)) return "{}";
    const auto allowed = shared_field_keys(p);
    std::vector<std::pair<std::string, json::Value>> out;
    out.reserve(kvs.size());
    for (auto & kv : kvs) {
        if (allowed.count(kv.first)) out.push_back(std::move(kv));
    }
    return encode_object(out);
}

SuzuStatus import_shared(const std::string & user_data_dir, const std::string & incoming, const Profile & p,
                         std::vector<std::string> * out_applied) {
    if (out_applied) out_applied->clear();
    std::error_code ec;
    if (!fs::is_directory(fs::u8path(user_data_dir), ec)) return SUZU_E_NOT_FOUND;
    std::vector<std::pair<std::string, json::Value>> in;
    std::string perr;
    if (!json::parse_flat_object(incoming, &in, &perr)) return SUZU_E_INVALID_ARGUMENT;

    const auto allowed = shared_field_keys(p);
    // 只写和本机当前值不同的项：值没变的不算“写入”，前端也就不必每次同步都重新部署
    std::map<std::string, std::string> current;
    std::string raw;
    std::vector<std::pair<std::string, json::Value>> cur_kv;
    if (read_json(user_data_dir, &raw, p) == SUZU_OK && json::parse_flat_object(raw, &cur_kv, &perr)) {
        for (const auto & kv : cur_kv) current[kv.first] = format_value(kv.second);
    }
    std::vector<std::pair<std::string, json::Value>> changes;
    for (const auto & kv : in) {
        if (!allowed.count(kv.first) || kv.second.kind == json::Value::Null) continue;
        auto it = current.find(kv.first);
        if (it != current.end() && it->second == format_value(kv.second)) continue;
        changes.push_back(kv);
    }
    if (changes.empty()) return SUZU_OK;

    std::string errors;
    const SuzuStatus st = write_json(user_data_dir, encode_object(changes), &errors, p);
    if (st == SUZU_E_VALIDATION) {
        // 批量写不进去（存在不合法值或快捷键冲突）：逐项写，跳过写不进去的
        for (const auto & kv : changes) {
            if (write_json(user_data_dir, encode_object({kv}), &errors, p) == SUZU_OK && out_applied) {
                out_applied->push_back(kv.first);
            }
        }
        return SUZU_OK;
    }
    if (st != SUZU_OK) return st;
    if (out_applied) {
        for (const auto & kv : changes) out_applied->push_back(kv.first);
    }
    return SUZU_OK;
}

}  // namespace suzu::input::settings
