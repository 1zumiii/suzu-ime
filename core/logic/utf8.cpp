#include "logic/utf8.h"

namespace suzu::logic {

// 与 Lua 5.4 utf8_decode（严格模式）一致：拒绝过长编码、代理区与超过 10FFFF 的码位
static bool decode_one(std::string_view s, size_t & i, uint32_t & cp) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { cp = c; i += 1; return true; }
    int n;
    uint32_t v;
    if (c >= 0xC0 && c < 0xE0) { n = 1; v = c & 0x1F; }
    else if (c >= 0xE0 && c < 0xF0) { n = 2; v = c & 0x0F; }
    else if (c >= 0xF0 && c < 0xF8) { n = 3; v = c & 0x07; }
    else return false;
    for (int k = 1; k <= n; k++) {
        if (i + k >= s.size()) return false;
        const auto cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) return false;
        v = (v << 6) | (cc & 0x3F);
    }
    static const uint32_t kMin[4] = {0, 0x80, 0x800, 0x10000};
    if (v < kMin[n] || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return false;
    cp = v;
    i += n + 1;
    return true;
}

bool utf8_decode(std::string_view s, std::vector<uint32_t> & out) {
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp;
        if (!decode_one(s, i, cp)) return false;
        out.push_back(cp);
    }
    return true;
}

int utf8_len(std::string_view s) {
    size_t i = 0;
    int n = 0;
    while (i < s.size()) {
        uint32_t cp;
        if (!decode_one(s, i, cp)) return -1;
        n++;
    }
    return n;
}

std::string utf8_char(uint32_t cp) {
    std::string o;
    if (cp < 0x80) o += static_cast<char>(cp);
    else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return o;
}

std::vector<std::string> utf8_chars(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t st = i;
        uint32_t cp;
        if (!decode_one(s, i, cp)) return {};
        out.emplace_back(s.substr(st, i - st));
    }
    return out;
}

std::string utf8_last(std::string_view s, int n) {
    auto ch = utf8_chars(s);
    if (ch.empty() || n <= 0) return "";
    std::string o;
    size_t from = ch.size() > static_cast<size_t>(n) ? ch.size() - n : 0;
    for (size_t k = from; k < ch.size(); k++) o += ch[k];
    return o;
}

int han_count(std::string_view s) {
    size_t i = 0;
    int n = 0;
    while (i < s.size()) {
        uint32_t cp;
        if (!decode_one(s, i, cp)) break;
        if ((cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF)) n++;
    }
    return n;
}

bool has_han_wide(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp;
        if (!decode_one(s, i, cp)) return false;
        if ((cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FFFF))
            return true;
    }
    return false;
}

bool has_non_ascii(std::string_view s) {
    for (unsigned char c : s) if (c >= 0x80) return true;
    return false;
}

bool has_cjk3(std::string_view s) {
    for (size_t i = 0; i + 2 < s.size(); i++) {
        const auto a = static_cast<unsigned char>(s[i]);
        const auto b = static_cast<unsigned char>(s[i + 1]);
        const auto c = static_cast<unsigned char>(s[i + 2]);
        if (a >= 0xE4 && a <= 0xE9 && b >= 0x80 && b <= 0xBF && c >= 0x80 && c <= 0xBF) return true;
    }
    return false;
}

bool is_lower_alpha(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) if (c < 'a' || c > 'z') return false;
    return true;
}

}  // namespace suzu::logic
