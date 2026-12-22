#include "config/yaml.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <stdexcept>

namespace suzu::config {

namespace {

struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

bool blank(char c) { return c == ' ' || c == '\t'; }
bool eol(char c) { return c == '\n' || c == '\0'; }
bool space(char c) { return blank(c) || eol(c); }
bool flow_mark(char c) { return c == ',' || c == '[' || c == ']' || c == '{' || c == '}'; }

void put_utf8(std::string & s, uint32_t c) {
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += static_cast<char>(0xE0 | c >> 12); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
    else { s += static_cast<char>(0xF0 | c >> 18); s += static_cast<char>(0x80 | (c >> 12 & 63)); s += static_cast<char>(0x80 | (c >> 6 & 63)); s += static_cast<char>(0x80 | (c & 63)); }
}

class Parser {
public:
    explicit Parser(std::string_view text) {
        if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
        s_.reserve(text.size() + 1);
        for (size_t i = 0; i < text.size(); i++) {               // 换行统一成 \n
            if (text[i] == '\0') throw Error("含有空字符");
            if (text[i] != '\r') s_ += text[i];
            else if (i + 1 >= text.size() || text[i + 1] != '\n') s_ += '\n';
        }
    }

    YamlPtr document() {
        next();
        while (at() == '%' && column() == 0) { skip_line(); next(); }
        if (mark("---")) { p_ += 3; next(); }
        YamlPtr v = done() ? std::make_shared<Yaml>() : block(-1, true);
        next();
        if (!done()) fail("缩进或结构不对");
        return v;
    }

    int line() const { return 1 + static_cast<int>(std::count(s_.begin(), s_.begin() + static_cast<long>(std::min(p_, s_.size())), '\n')); }

private:
    [[noreturn]] void fail(const char * why) const { throw Error(why); }
    char at(size_t k = 0) const { return p_ + k < s_.size() ? s_[p_ + k] : '\0'; }
    int column() const {
        const size_t nl = p_ ? s_.rfind('\n', p_ - 1) : std::string::npos;
        return static_cast<int>(nl == std::string::npos ? p_ : p_ - nl - 1);
    }
    bool mark(const char * m) const { return column() == 0 && s_.compare(p_, 3, m) == 0 && space(at(3)); }
    bool done() const { return p_ >= s_.size() || (column() == 0 && (mark("...") || mark("---"))); }
    void skip_line() { while (!eol(at())) p_++; }
    // 本行剩下的空白与注释。返回后停在行尾或下一个记号
    void inline_blank() {
        const size_t from = p_;
        while (blank(at())) p_++;
        if (at() == '#' && (p_ == 0 || p_ > from || s_[p_ - 1] == '\n')) skip_line();
    }
    void next() {                                                // 下一个记号，跨行
        for (;;) {
            inline_blank();
            if (p_ >= s_.size() || at() != '\n') return;
            p_++;
        }
    }
    void check_tabs() const {                                    // 只管行首的缩进；“键:”后面用制表符隔开是允许的
        for (size_t i = p_ - static_cast<size_t>(column()); i < p_ && blank(s_[i]); i++)
            if (s_[i] == '\t') fail("缩进里不能用制表符");
    }
    bool dash() const { return at() == '-' && space(at(1)); }

    static YamlPtr scalar(std::string text, bool plain) {
        auto v = std::make_shared<Yaml>();
        if (plain && (text.empty() || text == "~" || text == "null" || text == "Null" || text == "NULL")) return v;
        v->kind = Yaml::Scalar;
        v->text = std::move(text);
        return v;
    }

    struct Depth {
        explicit Depth(Parser & p) : p_(p) { if (++p_.depth_ > 200) p_.fail("嵌套太深"); }
        ~Depth() { p_.depth_--; }
        Parser & p_;
    };

    // 锚点与标签。标签只认得出形式，不改变取值（“!!str”除外）
    struct Props { std::string anchor; bool str = false; };
    Props props() {
        Props r;
        while (at() == '&' || at() == '!') {
            const size_t from = p_;
            while (!space(at()) && !(at() != '!' && flow_mark(at()))) p_++;
            const std::string word = s_.substr(from, p_ - from);
            if (word[0] == '&') r.anchor = word.substr(1);
            else r.str = word == "!!str" || word == "!";
            inline_blank();
        }
        return r;
    }
    YamlPtr keep(const Props & r, YamlPtr v) {
        if (r.str && v->kind == Yaml::Null) v = scalar("", false);
        if (!r.anchor.empty()) anchors_[r.anchor] = v;
        return v;
    }
    YamlPtr alias() {
        const size_t from = ++p_;
        while (!space(at()) && !flow_mark(at())) p_++;
        const auto it = anchors_.find(s_.substr(from, p_ - from));
        if (it == anchors_.end()) fail("别名没有定义");
        return it->second;
    }

    // 从当前记号读一个节点。parent 是外层的缩进；map 为假时这里不能直接开始一个映射（“键: 值”的值）
    YamlPtr block(int parent, bool map) {
        const Depth guard(*this);
        check_tabs();
        const int col = column();
        if (dash()) {
            if (!map) fail("列表要另起一行");
            return sequence(col);
        }
        if (map && is_key()) return mapping(col);
        const Props r = props();
        if (eol(at())) {                                         // 属性后面另起一行
            next();
            if (done() || column() <= parent) return keep(r, std::make_shared<Yaml>());
            return keep(r, block(parent, true));
        }
        if ((!r.anchor.empty() || r.str) && map && is_key()) fail("映射的锚点要另起一行");
        YamlPtr v;
        const char c = at();
        if (c == '*') v = alias();
        else if (c == '[' || c == '{') v = flow();
        else if (c == '|' || c == '>') return keep(r, literal(parent));
        else if (c == '"' || c == '\'') v = scalar(quoted(), false);
        else v = plain(parent, r.str);
        inline_blank();
        if (!eol(at())) fail(at() == ':' ? "一行里有多余的冒号" : "值后面有多余的内容");
        return keep(r, v);
    }

    YamlPtr sequence(int col) {
        auto v = std::make_shared<Yaml>();
        v->kind = Yaml::List;
        while (!done() && column() == col && dash()) {
            p_++;
            inline_blank();
            if (eol(at())) next();
            else { v->list.push_back(block(col, true)); next(); continue; }
            if (done() || column() <= col) v->list.push_back(std::make_shared<Yaml>());
            else { v->list.push_back(block(col, true)); next(); }
        }
        if (!done() && column() > col) fail("列表项的缩进不对");
        return v;
    }

    YamlPtr mapping(int col) {
        auto v = std::make_shared<Yaml>();
        v->kind = Yaml::Map;
        while (!done() && column() == col && !dash()) {
            check_tabs();
            if (at() == '?' && space(at(1))) fail("不支持复杂的键");
            if (!is_key()) fail("缺少冒号");
            std::string key = read_key();
            inline_blank();
            YamlPtr value;
            if (eol(at())) {
                next();
                if (!done() && (column() > col || (column() == col && dash()))) value = block(column() == col ? col - 1 : col, true);
                else value = std::make_shared<Yaml>();
            } else {
                value = block(col, false);
            }
            v->map.push_back({std::move(key), std::move(value)});
            next();
        }
        if (!done() && column() > col) fail("缩进不对");
        return v;
    }

    // 当前位置是不是“键:”。只往前看，不移动
    bool is_key() {
        const size_t save = p_;
        bool yes = false;
        if (at() == '"' || at() == '\'') {
            try { quoted(); yes = true; } catch (const Error &) {}
            while (blank(at())) p_++;
            yes = yes && at() == ':' && space(at(1));
        } else if (!flow_mark(at()) && at() != '#' && at() != '|' && at() != '>' && at() != '&' && at() != '*' && at() != '!') {
            for (; !eol(at()) && !yes; p_++) {
                if (at() == '#' && p_ > save && blank(s_[p_ - 1])) break;
                yes = at() == ':' && space(at(1));
            }
        }
        p_ = save;
        return yes;
    }
    std::string read_key() {
        std::string key;
        if (at() == '"' || at() == '\'') {
            key = quoted();
            while (blank(at())) p_++;
        } else {
            const size_t from = p_;
            while (!(at() == ':' && space(at(1)))) p_++;
            size_t to = p_;
            while (to > from && blank(s_[to - 1])) to--;
            key = s_.substr(from, to - from);
        }
        p_++;
        return key;
    }

    // 折行：两段之间一个换行变成空格，每多一个空行变成一个换行
    static void fold(std::string & out, int breaks) {
        if (breaks == 1) out += ' ';
        else out.append(static_cast<size_t>(breaks - 1), '\n');
    }

    void check_plain_start() const {
        const char c = at();
        if (std::string_view(",[]{}#&*!|>'\"%@`").find(c) != std::string_view::npos) fail("值的开头要加引号");
        if ((c == '-' || c == '?' || c == ':') && (space(at(1)) || (flow_ && flow_mark(at(1))))) fail("值的开头要加引号");
    }
    // 不带引号的一段，到行尾、注释或冒号为止
    std::string plain_line() {
        const size_t from = p_;
        size_t to = p_;
        while (!eol(at())) {
            if (at() == ':' && (space(at(1)) || (flow_ && flow_mark(at(1))))) break;
            if (at() == '#' && p_ > from && blank(s_[p_ - 1])) break;
            if (flow_ && flow_mark(at())) break;
            if (!blank(at())) to = p_ + 1;
            p_++;
        }
        p_ = to;
        return s_.substr(from, to - from);
    }
    YamlPtr plain(int parent, bool str) {
        check_plain_start();
        std::string out = plain_line();
        for (;;) {                                               // 缩进更深的后续行接着算
            const size_t save = p_;
            while (blank(at())) p_++;
            if (at() != '\n') { p_ = save; break; }
            int breaks = 0;
            while (at() == '\n') { breaks++; p_++; while (blank(at())) p_++; }
            if (done() || at() == '#' || (!flow_ && column() <= parent) || (flow_ && (flow_mark(at()) || at() == ':'))) { p_ = save; break; }
            if (!flow_ && is_key()) fail("缩进不对");
            fold(out, breaks);
            out += plain_line();
        }
        return scalar(std::move(out), !str);
    }

    std::string quoted() {
        const char q = at();
        std::string out;
        size_t kept = 0;                                         // 转义写出的空白不在折行时去掉
        for (p_++;;) {
            const char c = at();
            if (p_ >= s_.size()) fail("引号没有结束");
            if (c == q && q == '\'' && at(1) == q) { out += q; p_ += 2; continue; }
            if (c == q) { p_++; return out; }
            if (c == '\n') {
                while (out.size() > kept && blank(out.back())) out.pop_back();
                int breaks = 0;
                while (at() == '\n') { breaks++; p_++; while (blank(at())) p_++; }
                fold(out, breaks);
                continue;
            }
            if (c != '\\' || q == '\'') { out += c; p_++; continue; }
            p_++;
            const char e = at();
            p_++;
            int hex = 0;
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': case '\t': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '0': out += '\0'; break;
                case 'a': out += '\a'; break;
                case 'b': out += '\b'; break;
                case 'e': out += '\x1b'; break;
                case 'f': out += '\f'; break;
                case 'v': out += '\v'; break;
                case ' ': case '"': case '\\': case '/': case '\'': out += e; break;
                case 'N': put_utf8(out, 0x85); break;
                case '_': put_utf8(out, 0xA0); break;
                case 'L': put_utf8(out, 0x2028); break;
                case 'P': put_utf8(out, 0x2029); break;
                case 'x': hex = 2; break;
                case 'u': hex = 4; break;
                case 'U': hex = 8; break;
                case '\n': while (blank(at())) p_++; break;
                default: fail("不认识的转义");
            }
            if (hex) {
                uint32_t v = 0;
                for (; hex; hex--, p_++) {
                    const char h = at();
                    const int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (d < 0) fail("转义的编码不对");
                    v = v << 4 | static_cast<uint32_t>(d);
                }
                if (v > 0x10FFFF || (v >= 0xD800 && v < 0xE000)) fail("转义的编码不对");
                put_utf8(out, v);
            }
            kept = out.size();
        }
    }

    // “|”与“>”
    YamlPtr literal(int parent) {
        const bool folded = at() == '>';
        p_++;
        char chomp = 0;
        int indent = 0;
        for (; !space(at()); p_++) {
            if (at() == '+' || at() == '-') chomp = at();
            else if (at() >= '1' && at() <= '9') indent = std::max(parent, 0) + (at() - '0');
            else fail("多行文字的标记不对");
        }
        inline_blank();
        if (!eol(at())) fail("多行文字要另起一行");
        if (at() == '\n') p_++;
        std::vector<std::string> lines;
        size_t end = p_;
        while (p_ < s_.size()) {
            const size_t from = p_;
            size_t nl = s_.find('\n', p_);
            if (nl == std::string::npos) nl = s_.size();
            size_t k = from;
            while (k < nl && s_[k] == ' ') k++;
            const int col = static_cast<int>(k - from);
            const bool empty = k == nl;
            if (!empty) {
                if (!indent) { if (col <= parent) break; indent = std::max(col, 1); if (col == 0) indent = 0; }
                if (col < indent || (indent == 0 && parent >= 0)) break;
                if (col == 0 && (s_.compare(from, 3, "---") == 0 || s_.compare(from, 3, "...") == 0)) break;
            }
            lines.push_back(empty ? (indent && col > indent ? s_.substr(from + static_cast<size_t>(indent), nl - from - static_cast<size_t>(indent)) : "")
                                  : s_.substr(from + static_cast<size_t>(indent), nl - from - static_cast<size_t>(indent)));
            p_ = std::min(nl + 1, s_.size());
            if (!empty) end = p_;
        }
        size_t tail = 0;
        while (tail < lines.size() && lines[lines.size() - 1 - tail].empty()) tail++;
        const size_t n = lines.size() - tail;
        std::string out;
        int breaks = 0;
        bool more = false;                                       // 上一行缩进更深：不折
        for (size_t i = 0; i < n; i++) {
            const std::string & l = lines[i];
            if (!folded) { if (i) out += '\n'; out += l; continue; }
            if (l.empty()) { breaks++; continue; }
            const bool deep = blank(l[0]);
            if (!out.empty()) {
                if (!more && !deep) fold(out, breaks + 1);
                else out.append(static_cast<size_t>(breaks + 1), '\n');
            } else out.append(static_cast<size_t>(breaks), '\n');
            out += l;
            breaks = 0;
            more = deep;
        }
        if (chomp != '-' && n) out += '\n';
        if (chomp == '+') out.append(tail, '\n');
        p_ = end;
        if (p_ && p_ < s_.size() && s_[p_ - 1] == '\n') p_--;    // 停在行尾，与其他标量一致
        return scalar(std::move(out), false);
    }

    YamlPtr flow_value() {
        const Props r = props();
        next();
        const char c = at();
        if (c == '*') return keep(r, alias());
        if (c == '[' || c == '{') return keep(r, flow());
        if (c == '"' || c == '\'') return keep(r, scalar(quoted(), false));
        if (c == ',' || c == ']' || c == '}' || c == ':') return keep(r, std::make_shared<Yaml>());
        return keep(r, plain(-1, r.str));
    }
    YamlPtr flow() {
        const Depth guard(*this);
        const bool map = at() == '{';
        const char close = map ? '}' : ']';
        const int outer = flow_++;
        auto v = std::make_shared<Yaml>();
        v->kind = map ? Yaml::Map : Yaml::List;
        p_++;
        for (;;) {
            next();
            if (p_ >= s_.size()) fail("括号没有结束");
            if (at() == close) { p_++; break; }
            if (at() == ',') fail("多余的逗号");
            const bool is_quoted = at() == '"' || at() == '\'';
            const YamlPtr first = flow_value();
            next();
            if (at() == ':' && (is_quoted || space(at(1)) || flow_mark(at(1)))) {
                if (first->kind == Yaml::List || first->kind == Yaml::Map) fail("不支持复杂的键");
                p_++;
                next();
                const YamlPtr value = flow_value();
                std::string key = first->kind == Yaml::Null ? "null" : first->text;
                if (map) v->map.push_back({std::move(key), value});
                else {
                    auto pair = std::make_shared<Yaml>();
                    pair->kind = Yaml::Map;
                    pair->map.push_back({std::move(key), value});
                    v->list.push_back(pair);
                }
                next();
            } else if (map) {
                if (first->kind == Yaml::List || first->kind == Yaml::Map) fail("不支持复杂的键");
                v->map.push_back({first->kind == Yaml::Null ? "null" : first->text, std::make_shared<Yaml>()});
            } else {
                v->list.push_back(first);
            }
            if (at() == ',') p_++;
            else if (at() != close) fail("缺少逗号或括号没有结束");
        }
        flow_ = outer;
        return v;
    }

    std::string s_;
    size_t p_ = 0;
    int flow_ = 0, depth_ = 0;
    std::map<std::string, YamlPtr> anchors_;
};

}  // namespace

YamlPtr parse_yaml(std::string_view text, std::string * err) {
    int line = 1;
    try {
        Parser p(text);
        try {
            return p.document();
        } catch (const Error &) {
            line = p.line();
            throw;
        }
    } catch (const std::exception & e) {
        if (err) *err = "第 " + std::to_string(line) + " 行：" + e.what();
        return nullptr;
    }
}

}  // namespace suzu::config
