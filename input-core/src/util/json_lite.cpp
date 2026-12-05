#include "util/json_lite.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace suzu::input::json {

std::string quote(const std::string & s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string number(double v) {
    if (!std::isfinite(v)) return "null";
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.15g", v);
    return buf;
}

char * dup(const std::string & s) {
    char * p = static_cast<char *>(std::malloc(s.size() + 1));
    if (!p) return nullptr;
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
    return p;
}

namespace {

struct Parser {
    const std::string & t;
    size_t i = 0;
    std::string err;

    void ws() {
        while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) i++;
    }
    bool fail(const char * why) {
        if (err.empty()) err = why;
        return false;
    }
    static void put_utf8(std::string * out, uint32_t cp) {
        if (cp < 0x80) {
            out->push_back((char)cp);
        } else if (cp < 0x800) {
            out->push_back((char)(0xC0 | (cp >> 6)));
            out->push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out->push_back((char)(0xE0 | (cp >> 12)));
            out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out->push_back((char)(0xF0 | (cp >> 18)));
            out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    bool hex4(uint32_t * v) {
        if (i + 4 > t.size()) return false;
        *v = 0;
        for (int k = 0; k < 4; k++) {
            char c = t[i++];
            *v <<= 4;
            if (c >= '0' && c <= '9') *v |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') *v |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') *v |= (uint32_t)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string * out) {
        if (i >= t.size() || t[i] != '"') return fail("需要字符串");
        i++;
        while (i < t.size()) {
            unsigned char c = (unsigned char)t[i++];
            if (c == '"') return true;
            if (c < 0x20) return fail("字符串里有控制字符");
            if (c != '\\') { out->push_back((char)c); continue; }
            if (i >= t.size()) break;
            char e = t[i++];
            switch (e) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    uint32_t cp;
                    if (!hex4(&cp)) return fail("\\u 转义不完整");
                    if (cp >= 0xD800 && cp < 0xDC00) {   // 代理对
                        uint32_t lo;
                        if (i + 2 > t.size() || t[i] != '\\' || t[i + 1] != 'u') return fail("代理对不完整");
                        i += 2;
                        if (!hex4(&lo) || lo < 0xDC00 || lo >= 0xE000) return fail("代理对不完整");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp < 0xE000) {
                        return fail("代理对不完整");
                    }
                    put_utf8(out, cp);
                    break;
                }
                default: return fail("未知转义");
            }
        }
        return fail("字符串没有结束");
    }
    bool literal(const char * word) {
        size_t n = std::strlen(word);
        if (t.compare(i, n, word) != 0) return false;
        i += n;
        return true;
    }
    bool skip_nested(int depth) {   // 跳过对象或数组
        if (depth > 32) return fail("嵌套太深");
        char open = t[i], close = open == '{' ? '}' : ']';
        i++;
        ws();
        if (i < t.size() && t[i] == close) { i++; return true; }
        while (i < t.size()) {
            if (open == '{') {
                std::string k;
                if (!string(&k)) return false;
                ws();
                if (i >= t.size() || t[i] != ':') return fail("需要冒号");
                i++;
            }
            Value v;
            if (!value(&v, depth + 1)) return false;
            ws();
            if (i < t.size() && t[i] == ',') { i++; ws(); continue; }
            if (i < t.size() && t[i] == close) { i++; return true; }
            return fail("需要逗号或结束括号");
        }
        return fail("括号没有结束");
    }
    bool value(Value * v, int depth) {
        ws();
        if (i >= t.size()) return fail("缺少值");
        char c = t[i];
        if (c == '"') { v->kind = Value::String; return string(&v->str); }
        if (c == '{' || c == '[') { v->kind = Value::Nested; return skip_nested(depth); }
        if (literal("true")) { v->kind = Value::Bool; v->b = true; return true; }
        if (literal("false")) { v->kind = Value::Bool; v->b = false; return true; }
        if (literal("null")) { v->kind = Value::Null; return true; }
        // 数字：按 JSON 语法检查，再交给 strtod
        size_t s = i;
        if (t[i] == '-') i++;
        if (i >= t.size() || !(t[i] >= '0' && t[i] <= '9')) return fail("值的格式不对");
        if (t[i] == '0') i++;
        else while (i < t.size() && t[i] >= '0' && t[i] <= '9') i++;
        if (i < t.size() && t[i] == '.') {
            i++;
            if (i >= t.size() || !(t[i] >= '0' && t[i] <= '9')) return fail("数字格式不对");
            while (i < t.size() && t[i] >= '0' && t[i] <= '9') i++;
        }
        if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
            i++;
            if (i < t.size() && (t[i] == '+' || t[i] == '-')) i++;
            if (i >= t.size() || !(t[i] >= '0' && t[i] <= '9')) return fail("数字格式不对");
            while (i < t.size() && t[i] >= '0' && t[i] <= '9') i++;
        }
        std::string num = t.substr(s, i - s);
        v->kind = Value::Number;
        v->num = std::strtod(num.c_str(), nullptr);
        return true;
    }
};

}  // namespace

bool parse_flat_object(const std::string & text, std::vector<std::pair<std::string, Value>> * out, std::string * err) {
    Parser p{text};
    out->clear();
    auto done = [&](bool ok) {
        if (!ok && err) *err = p.err.empty() ? "JSON 格式不对" : p.err;
        return ok;
    };
    p.ws();
    if (p.i >= text.size() || text[p.i] != '{') return done(p.fail("需要一个 JSON 对象"));
    p.i++;
    p.ws();
    if (p.i < text.size() && text[p.i] == '}') {
        p.i++;
    } else {
        while (true) {
            p.ws();
            std::string key;
            if (!p.string(&key)) return done(false);
            p.ws();
            if (p.i >= text.size() || text[p.i] != ':') return done(p.fail("需要冒号"));
            p.i++;
            Value v;
            if (!p.value(&v, 1)) return done(false);
            bool replaced = false;
            for (auto & kv : *out)
                if (kv.first == key) { kv.second = v; replaced = true; }
            if (!replaced) out->emplace_back(std::move(key), std::move(v));
            p.ws();
            if (p.i < text.size() && text[p.i] == ',') { p.i++; continue; }
            if (p.i < text.size() && text[p.i] == '}') { p.i++; break; }
            return done(p.fail("需要逗号或右花括号"));
        }
    }
    p.ws();
    if (p.i != text.size()) return done(p.fail("对象后面还有多余内容"));
    return done(true);
}

}  // namespace suzu::input::json
