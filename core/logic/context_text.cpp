#include "logic/context_text.h"

#include <vector>

#include "logic/utf8.h"

namespace suzu::logic {

namespace {
bool bad_ascii(char c) {
    switch (c) {
    case '\\': case '/': case '_': case '=': case '<': case '>': case '{': case '}': case '[': case ']':
    case '|': case '`': case '@': case '#': case '^': case '~': case '$': case '%': case '*': case '+': case '&':
        return true;
    default:
        return false;
    }
}
bool is_alnum_ascii(const std::string & c) {
    if (c.size() != 1) return false;
    const char x = c[0];
    return (x >= '0' && x <= '9') || (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z');
}
constexpr int kMaxAsciiRun = 10;

const char * const kNav[] = {"Left", "Right", "Up", "Down", "Home", "End", "Page_Up", "Page_Down"};

bool ends_with_nav(const std::string & k) {
    for (const char * n : kNav) {
        const std::string name = n;
        if (k == name) return true;
        if (k.size() > name.size() && k.compare(k.size() - name.size(), name.size(), name) == 0) return true;
    }
    return false;
}
bool ctrl_edit(const std::string & k) {
    if (k.size() != 9 || k.compare(0, 8, "Control+") != 0) return false;
    const char c = k[8];
    return c == 'z' || c == 'y' || c == 'v' || c == 'x' || c == 'Z' || c == 'Y' || c == 'V' || c == 'X';
}
}  // namespace

std::string strip_spaces(const std::string & text) {
    std::string o;
    o.reserve(text.size());
    for (char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r') continue;
        o += c;
    }
    return o;
}

std::string clean_context(const std::string & t) {
    if (t.empty()) return "";
    std::vector<uint32_t> cps;
    // Lua 版用 utf8.codes 遍历，遇到非法 UTF-8 会报错，由调用方的 pcall 兜住，结果按没有上文处理
    if (!utf8_decode(t, cps)) return "";
    std::vector<std::string> chars;
    chars.reserve(cps.size());
    for (uint32_t cp : cps) chars.push_back(utf8_char(cp));
    std::vector<std::string> out;
    int run = 0;
    bool hit_bad = false;
    const long n = static_cast<long>(chars.size());
    const long stop = std::max(1L, n - 80);
    for (long i = n; i >= stop; i--) {
        const std::string & c = chars[i - 1];
        const uint32_t cp = cps[i - 1];
        if ((c.size() == 1 && bad_ascii(c[0])) || (cp >= 0x2500 && cp <= 0x259F)) { hit_bad = true; break; }
        if (is_alnum_ascii(c)) {
            run++;
            if (run > kMaxAsciiRun) {
                for (int k = 0; k < run - 1 && !out.empty(); k++) out.pop_back();
                break;
            }
        } else {
            run = 0;
        }
        out.push_back(c);
    }
    std::string str;
    for (auto it = out.rbegin(); it != out.rend(); ++it) str += *it;
    if (hit_bad) {
        // gsub("^%w+", "")：去掉开头的字母数字
        size_t k = 0;
        while (k < str.size() && is_alnum_ascii(std::string(1, str[k]))) k++;
        str = str.substr(k);
    }
    const int len = utf8_len(str);
    if (len < 2) return "";
    return str;
}

bool processor_edit_key(const std::string & k) {
    if (k == "BackSpace" || k == "Delete" || k == "Control+BackSpace" || k == "Control+Delete" || ctrl_edit(k))
        return true;
    if (k == "Return" || k == "KP_Enter") return true;
    return ends_with_nav(k);
}

bool app_ctx_edit_key(const std::string & k) {
    if (k == "BackSpace" || k == "Delete" || k == "Return" || k == "KP_Enter" || k == "Control+BackSpace" ||
        k == "Control+Delete" || ctrl_edit(k))
        return true;
    return ends_with_nav(k);
}

}  // namespace suzu::logic
