#include "logic/rerank_text.h"

#include <cctype>
#include <ctime>

#include "logic/clock.h"
#include "logic/utf8.h"

namespace suzu::logic::rerank_text {

std::string now_hms(const char * fmt) {
    std::time_t t = static_cast<std::time_t>(now_sec());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

// 下一个 UTF-8 字符的字节长度（Lua 模式 [\1-\127\194-\244][\128-\191]*）；不匹配返回 0
size_t char_len_at(const std::string & s, size_t i) {
    if (i >= s.size()) return 0;
    const auto c = static_cast<unsigned char>(s[i]);
    if (!((c >= 1 && c <= 127) || (c >= 194 && c <= 244))) return 0;
    size_t j = i + 1;
    while (j < s.size() && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) j++;
    return j - i;
}

std::vector<std::string> lua_chars(const std::string & s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t n = char_len_at(s, i);
        if (n == 0) { i++; continue; }   // gmatch 跳过不匹配的字节
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

int common_chars(const std::string & a, const std::string & b) {
    int n = 0;
    size_t i = 0;
    while (i < a.size() && i < b.size()) {
        size_t len = char_len_at(a, i);
        if (len == 0 || b.compare(i, len, a, i, len) != 0) break;
        n++;
        i += len;
    }
    return n;
}

std::string tail_chars(const std::string & s, int n) {
    const int len = utf8_len(s);
    if (len < 0 || len <= n) return s;
    return utf8_last(s, n);
}

bool is_w_or_p(unsigned char c) { return c < 128 && (std::isalnum(c) || std::ispunct(c)); }

// 中文与英文、数字、标点之间加空格（原 mixed_spaces 的两次 gsub）
std::string mixed_spaces(const std::string & s) {
    std::string a;
    size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c >= 0xE4 && c <= 0xE9) {
            size_t j = i + 1;
            while (j < s.size() && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) j++;
            if (j < s.size() && is_w_or_p(static_cast<unsigned char>(s[j]))) {
                a += s.substr(i, j - i);
                a += ' ';
                a += s[j];
                i = j + 1;
                continue;
            }
        }
        a += s[i];
        i++;
    }
    std::string b;
    i = 0;
    while (i < a.size()) {
        const auto c = static_cast<unsigned char>(a[i]);
        if (is_w_or_p(c) && i + 1 < a.size()) {
            const auto d = static_cast<unsigned char>(a[i + 1]);
            if (d >= 0xE4 && d <= 0xE9) {
                b += a[i];
                b += ' ';
                b += a[i + 1];
                i += 2;
                continue;
            }
        }
        b += a[i];
        i++;
    }
    return b;
}

}  // namespace suzu::logic::rerank_text
