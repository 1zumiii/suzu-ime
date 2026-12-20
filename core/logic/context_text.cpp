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
// 带任意修饰键的退格或删除：Control+BackSpace、Alt+BackSpace（macOS 的 Option+Delete）、Super+BackSpace、Shift+Delete 等。
// 宿主多按词、按行删除，或删掉选区，删了多少无法推算
bool modified_delete(const std::string & k) {
    const auto plus = k.rfind('+');
    if (plus == std::string::npos) return false;
    const std::string base = k.substr(plus + 1);
    return base == "BackSpace" || base == "Delete";
}
std::string strip_lock(const std::string & k) {
    std::string s = k;
    for (size_t p; (p = s.find("Lock+")) != std::string::npos;) s.erase(p, 5);
    return s;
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

std::string clean_context(const std::string & t, int look) {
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
    const long stop = std::max(1L, n - std::max(1, look));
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
    if (k == "BackSpace" || k == "Delete" || modified_delete(k) || ctrl_edit(k)) return true;
    if (k == "Return" || k == "KP_Enter") return true;
    return ends_with_nav(k);
}

bool app_ctx_edit_key(const std::string & k) {
    if (k == "BackSpace" || k == "Delete" || k == "Return" || k == "KP_Enter" || modified_delete(k) || ctrl_edit(k))
        return true;
    return ends_with_nav(k);
}

EditKey edit_key_kind(const std::string & repr) {
    const std::string k = strip_lock(repr);
    if (k == "BackSpace") return EditKey::Backspace;
    if (k == "Delete") return EditKey::Delete;
    return processor_edit_key(k) ? EditKey::Other : EditKey::None;
}

namespace {
// 与前一个字组成一个字形簇、单独删除时宿主行为不一致的码位
bool joins_previous(uint32_t cp) {
    return cp == 0x200D || cp == 0x20E3 || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
           (cp >= 0x1F1E6 && cp <= 0x1F1FF) || (cp >= 0xE0020 && cp <= 0xE007F) || (cp >= 0xE0100 && cp <= 0xE01EF);
}
}  // namespace

std::optional<std::string> drop_last_char(const std::string & text) {
    if (text.empty()) return std::string();
    std::vector<uint32_t> cps;
    if (!utf8_decode(text, cps) || cps.empty()) return std::nullopt;
    const uint32_t last = cps.back();
    if (joins_previous(last)) return std::nullopt;
    if (cps.size() >= 2 && cps[cps.size() - 2] == 0x200D) return std::nullopt;
    std::string out;
    for (size_t i = 0; i + 1 < cps.size(); i++) out += utf8_char(cps[i]);
    return out;
}

std::string append_commit_once(const std::string & base, const std::string & extra) {
    if (extra.empty()) return base;
    if (base.size() >= extra.size() &&
        base.compare(base.size() - extra.size(), extra.size(), extra) == 0) {
        return base;
    }
    return base + extra;
}

std::string apply_formula_context(const std::string & raw_ctx, const std::string & surface,
                                  const std::string & semantic, bool active) {
    if (!active || surface.empty() || semantic.empty() || surface == semantic) return raw_ctx;
    if (raw_ctx.size() < surface.size()) return raw_ctx;
    if (raw_ctx.compare(raw_ctx.size() - surface.size(), surface.size(), surface) != 0) return raw_ctx;
    return raw_ctx.substr(0, raw_ctx.size() - surface.size()) + semantic;
}

}  // namespace suzu::logic
