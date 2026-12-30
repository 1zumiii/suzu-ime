#include "sync/folder_protocol.h"

#include <algorithm>
#include <map>
#include <utility>

#include "util/json_lite.h"

namespace suzu::input::sync {

namespace {

using Fields = std::map<std::string, json::Value>;
constexpr size_t kId = 16;
constexpr char kSuffix[] = ".szsync";
constexpr const char * kKinds[] = {"sync", "rotate", "clean_old", "remove_device"};

bool read(const std::string & text, Fields * out) {
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(text, &kv, &err)) return false;
    for (auto & e : kv) (*out)[e.first] = std::move(e.second);
    return true;
}

std::string str(const Fields & f, const char * key) {
    const auto it = f.find(key);
    return it != f.end() && it->second.kind == json::Value::String ? it->second.str : std::string();
}

bool flag(const Fields & f, const char * key) {
    const auto it = f.find(key);
    return it != f.end() && it->second.kind == json::Value::Bool && it->second.b;
}

// 文件名里没有换行，一串名字就写成一个字符串，每行一个
std::string lines(const std::vector<std::string> & v) {
    std::string s;
    for (const auto & x : v) s += (s.empty() ? "" : "\n") + x;
    return json::quote(s);
}

std::vector<std::string> list(const Fields & f, const char * key) {
    std::vector<std::string> out;
    const std::string s = str(f, key);
    for (size_t at = 0; at < s.size();) {
        const size_t end = std::min(s.find('\n', at), s.size());
        if (end > at) out.push_back(s.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

bool is_id(const std::string & s, size_t at) {
    return s.size() >= at + kId && std::all_of(s.begin() + static_cast<std::ptrdiff_t>(at), s.begin() + static_cast<std::ptrdiff_t>(at + kId),
                                               [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string b(bool v) { return v ? "true" : "false"; }

}  // namespace

std::string bundle_name(const std::string & space, const std::string & slot) { return space + "-" + slot + kSuffix; }
std::string moved_name(const std::string & space) { return space + ".moved"; }

bool parse_bundle_name(const std::string & name, std::string * space, std::string * slot) {
    if (name.size() != kId * 2 + 1 + sizeof kSuffix - 1 || !is_id(name, 0) || name[kId] != '-' || !is_id(name, kId + 1) ||
        name.compare(kId * 2 + 1, std::string::npos, kSuffix) != 0) return false;
    if (space) *space = name.substr(0, kId);
    if (slot) *slot = name.substr(kId + 1, kId);
    return true;
}

std::string to_json(const Task & v) {
    return std::string("{\"task\":\"") + kKinds[v.kind] + "\",\"slot\":" + json::quote(v.slot) + ",\"force\":" + b(v.force) + "}";
}

std::string to_json(const Plan & v) {
    return "{\"run\":" + std::to_string(v.run) + ",\"dir\":" + json::quote(v.dir) + ",\"moved\":" + json::quote(v.moved) +
           ",\"own\":" + json::quote(v.own) + ",\"known\":" + lines(v.known) + ",\"spaces\":" + lines(v.spaces) + "}";
}

std::string to_json(const Report & v) {
    return "{\"unread\":" + lines(v.unread) + ",\"gone\":" + lines(v.gone) + ",\"retried\":" + lines(v.retried) + "}";
}

std::string to_json(const Step & v) {
    return "{\"error\":" + json::quote(v.error) + ",\"busy\":" + b(v.busy) + ",\"moved\":" + b(v.moved) + ",\"refetch\":" + lines(v.refetch) +
           ",\"upload\":" + lines(v.upload) + ",\"erase\":" + lines(v.erase) + ",\"blocked\":" + lines(v.blocked) + "}";
}

bool from_json(const std::string & text, Task * out) {
    Fields f;
    if (!read(text, &f)) return false;
    const std::string kind = str(f, "task");
    for (int i = 0; i < 4; i++) {
        if (kind != kKinds[i]) continue;
        *out = {static_cast<Task::Kind>(i), str(f, "slot"), flag(f, "force")};
        return true;
    }
    return false;
}

bool from_json(const std::string & text, Plan * out) {
    Fields f;
    if (!read(text, &f) || f["run"].kind != json::Value::Number) return false;
    *out = {static_cast<uint64_t>(f["run"].num), str(f, "dir"), str(f, "moved"), str(f, "own"), list(f, "known"), list(f, "spaces")};
    return true;
}

bool from_json(const std::string & text, Report * out) {
    Fields f;
    if (!read(text, &f)) return false;
    *out = {list(f, "unread"), list(f, "gone"), list(f, "retried")};
    return true;
}

bool from_json(const std::string & text, Step * out) {
    Fields f;
    if (!read(text, &f)) return false;
    *out = {};
    out->error = str(f, "error");
    out->busy = flag(f, "busy");
    out->moved = flag(f, "moved");
    out->refetch = list(f, "refetch");
    out->upload = list(f, "upload");
    out->erase = list(f, "erase");
    out->blocked = list(f, "blocked");
    return true;
}

}  // namespace suzu::input::sync
