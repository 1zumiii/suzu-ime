#include "logic/json.h"

#include <cmath>
#include <cstdio>

namespace suzu::logic {

JValue & JValue::push(JValue v) {
    if (kind_ != Kind::Arr) { *this = array(); }
    arr_.push_back(std::move(v));
    return arr_.back();
}

JValue & JValue::set(const std::string & key, JValue v) {
    if (kind_ != Kind::Obj) { *this = object(); }
    if (v.is_null()) {
        obj_.erase(key);
        static JValue dummy;
        dummy = JValue();
        return dummy;
    }
    return obj_[key] = std::move(v);
}

const JValue * JValue::get(const std::string & key) const {
    auto it = obj_.find(key);
    return it == obj_.end() ? nullptr : &it->second;
}

size_t JValue::size() const { return kind_ == Kind::Arr ? arr_.size() : obj_.size(); }

void json_escape_to(const std::string & s, std::string & out) {
    out += '"';
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20 || c == 0x7f) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else out += static_cast<char>(c);
    }
    out += '"';
}

void JValue::encode_to(std::string & out) const {
    switch (kind_) {
    case Kind::Null: out += "null"; return;
    case Kind::Bool: out += b_ ? "true" : "false"; return;
    case Kind::Int: out += std::to_string(i_); return;
    case Kind::Num: {
        if (std::isnan(d_) || std::isinf(d_)) { out += "null"; return; }
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.6g", d_);
        out += buf;
        return;
    }
    case Kind::Str: json_escape_to(s_, out); return;
    case Kind::Arr: {
        out += '[';
        for (size_t i = 0; i < arr_.size(); i++) {
            if (i) out += ',';
            arr_[i].encode_to(out);
        }
        out += ']';
        return;
    }
    case Kind::Obj: {
        if (obj_.empty()) { out += "[]"; return; }
        out += '{';
        bool first = true;
        for (const auto & [k, v] : obj_) {
            if (!first) out += ',';
            first = false;
            json_escape_to(k, out);
            out += ':';
            v.encode_to(out);
        }
        out += '}';
        return;
    }
    }
}

std::string JValue::encode() const {
    std::string o;
    encode_to(o);
    return o;
}

}  // namespace suzu::logic
