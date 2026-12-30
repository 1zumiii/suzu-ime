#include "sync/space_code.h"

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "util/json_lite.h"

namespace suzu::input::sync {

namespace {

constexpr char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";   // 没有 I、L、O、U
constexpr size_t kDigits = 24, kLength = 25;
constexpr char kInviteHead[] = "SUZU-SYNC-1.";
constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int value_of(char c) {
    const char * p = c ? std::strchr(kAlphabet, c) : nullptr;
    return p ? static_cast<int>(p - kAlphabet) : -1;
}

bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// GF(32) 里乘以 x，模 x^5 + x^2 + 1
int times_x(int v) {
    v <<= 1;
    return v & 32 ? v ^ 37 : v;
}

// 每一位乘以不同的非零系数再相加：抄错任意一个字符、调换任意两个不同的字符，结果都会变
char check_of(const std::string & digits) {
    int sum = 0;
    for (size_t i = 0; i < kDigits; i++) sum = times_x(sum ^ value_of(digits[i]));
    return kAlphabet[sum];
}

std::string bits_of(const std::string & code) {
    std::string out;
    uint32_t acc = 0;
    int n = 0;
    for (size_t i = 0; i < kDigits; i++) {
        acc = acc << 5 | static_cast<uint32_t>(value_of(code[i]));
        for (n += 5; n >= 8; n -= 8) out += static_cast<char>(acc >> (n - 8));
        acc &= (1u << n) - 1;
    }
    return out;
}

std::string base64(const std::string & s) {
    std::string out;
    uint32_t acc = 0;
    int n = 0;
    for (unsigned char c : s) {
        acc = acc << 8 | c;
        for (n += 8; n >= 6; n -= 6) out += kBase64[acc >> (n - 6) & 63];
        acc &= (1u << n) - 1;
    }
    if (n) out += kBase64[acc << (6 - n) & 63];
    return out;
}

// 读到第一个不认识的字符为止，中间的空白跳过
std::string unbase64(const std::string & s, size_t at) {
    std::string out;
    uint32_t acc = 0;
    int n = 0;
    for (; at < s.size(); at++) {
        if (space(s[at])) continue;
        const char * p = s[at] ? std::strchr(kBase64, s[at]) : nullptr;
        if (!p) break;
        acc = acc << 6 | static_cast<uint32_t>(p - kBase64);
        if ((n += 6) >= 8) out += static_cast<char>(acc >> (n -= 8));
        acc &= (1u << n) - 1;
    }
    return out;
}

bool has_userinfo(const std::string & address) {
    const size_t at = address.find("://"), from = at == std::string::npos ? 0 : at + 3;
    return address.substr(from, address.find_first_of("/?#", from) - from).find('@') != std::string::npos;
}

}  // namespace

std::string make_space_code() {
    unsigned char raw[kDigits];
    if (!random_bytes(raw, sizeof raw)) return {};
    std::string code;
    for (unsigned char b : raw) code += kAlphabet[b & 31];
    wipe(raw, sizeof raw);
    return code + check_of(code);
}

bool normalize_space_code(const std::string & text, std::string * code) {
    std::string s;
    for (char c : text) {
        if (space(c) || c == '-') continue;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (value_of(c) < 0 || s.size() == kLength) return false;
        s += c;
    }
    if (s.size() != kLength || check_of(s) != s.back()) return false;
    *code = std::move(s);
    return true;
}

std::string display_space_code(const std::string & code) {
    std::string out;
    for (size_t i = 0; i < code.size(); i++) {
        if (i && i % 5 == 0) out += '-';
        out += code[i];
    }
    return out;
}

bool derive_space(const std::string & code, SpaceKey * out) {
    std::string c;
    if (!normalize_space_code(code, &c)) return false;
    std::string bits = bits_of(c), key = blake2b(bits, 32, "suzu offline sync key 1");
    std::memcpy(out->key.data(), key.data(), 32);
    out->id = to_hex(blake2b(bits, 8, "suzu offline sync space 1"));
    wipe(&bits[0], bits.size());
    wipe(&key[0], key.size());
    return true;
}

std::string encode_invite(const Invite & v) {
    std::string code;
    if (!normalize_space_code(v.code, &code) || has_userinfo(v.address)) return {};
    const std::string body = "{\"service\":" + json::quote(v.service) + ",\"address\":" + json::quote(v.address) +
                             ",\"account\":" + json::quote(v.account) + ",\"code\":" + json::quote(code) + "}";
    return kInviteHead + base64(blake2b(body, 4) + body) + ".";
}

bool parse_invite(const std::string & text, Invite * out) {
    // 折行可能落在开头那几个字符中间，先去掉空白再找
    std::string t;
    for (char c : text) if (!space(c)) t += c;
    const size_t at = t.find(kInviteHead);
    if (at == std::string::npos) return false;
    const std::string raw = unbase64(t, at + sizeof kInviteHead - 1);
    if (raw.size() < 5 || blake2b(raw.substr(4), 4) != raw.substr(0, 4)) return false;
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(raw.substr(4), &kv, &err)) return false;
    Invite v;
    for (const auto & [k, x] : kv) {
        if (x.kind != json::Value::String) continue;
        if (k == "service") v.service = x.str;
        else if (k == "address") v.address = x.str;
        else if (k == "account") v.account = x.str;
        else if (k == "code") v.code = x.str;
    }
    if (!normalize_space_code(v.code, &v.code)) return false;
    *out = std::move(v);
    return true;
}

}  // namespace suzu::input::sync
