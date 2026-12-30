#include "sync/remote/webdav.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>

namespace suzu::input::sync::remote {

namespace {

struct Node {
    std::string space, name, text;
    std::vector<Node> children;
    const Node * child(const std::string & n) const {
        for (const auto & c : children) if (c.space == "DAV:" && c.name == n) return &c;
        return nullptr;
    }
    std::string text_of(const std::string & n) const { const Node * c = child(n); return c ? c->text : std::string(); }
};

constexpr char kBlank[] = " \t\r\n";

std::string trimmed(const std::string & s) {
    const size_t a = s.find_first_not_of(kBlank), z = s.find_last_not_of(kBlank);
    return a == std::string::npos ? std::string() : s.substr(a, z - a + 1);
}

void append_utf8(std::string * o, uint32_t c) {
    if (c < 0x80) { *o += static_cast<char>(c); return; }
    const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    *o += static_cast<char>((0xFF00 >> (more + 1) & 0xFF) | c >> (6 * more));
    for (int i = more - 1; i >= 0; i--) *o += static_cast<char>(0x80 | (c >> (6 * i) & 0x3F));
}

std::string unescape(const std::string & s) {
    static const std::map<std::string, char> named = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos) { o += s[i]; continue; }
        const std::string e = s.substr(i + 1, end - i - 1);
        if (const auto it = named.find(e); it != named.end()) {
            o += it->second;
        } else if (e.size() > 1 && e[0] == '#') {
            const long c = e[1] == 'x' ? std::strtol(e.c_str() + 2, nullptr, 16) : std::strtol(e.c_str() + 1, nullptr, 10);
            if (c > 0 && c <= 0x10FFFF) append_utf8(&o, static_cast<uint32_t>(c));
        }
        i = end;
    }
    return o;
}

// 只够读 207 响应：标签、命名空间、实体和 CDATA。有 DTD、标签不配对或嵌套太深时失败
class Xml {
public:
    explicit Xml(const std::string & s) : s_(s) {}
    bool parse(Node * root) {
        Node top;
        if (!content(&top, {}, "", 0) || top.children.size() != 1) return false;
        *root = std::move(top.children[0]);
        return true;
    }

private:
    using Scope = std::map<std::string, std::string>;
    static constexpr int kDeepest = 32;

    bool at(const char * what) const { return s_.compare(i_, std::char_traits<char>::length(what), what) == 0; }

    bool content(Node * into, const Scope & scope, const std::string & until, int depth) {
        while (i_ < s_.size()) {
            if (s_[i_] != '<') {
                const size_t end = std::min(s_.find('<', i_), s_.size());
                into->text += unescape(s_.substr(i_, end - i_));
                i_ = end;
            } else if (at("<?")) {
                if (!skip("?>")) return false;
            } else if (at("<!--")) {
                if (!skip("-->")) return false;
            } else if (at("<![CDATA[")) {
                const size_t from = i_ + 9;
                if (!skip("]]>")) return false;
                into->text += s_.substr(from, i_ - 3 - from);
            } else if (at("<!")) {
                return false;
            } else if (at("</")) {
                const size_t end = s_.find('>', i_);
                if (end == std::string::npos || trimmed(s_.substr(i_ + 2, end - i_ - 2)) != until) return false;
                i_ = end + 1;
                return true;
            } else if (!element(into, scope, depth + 1)) {
                return false;
            }
        }
        return until.empty();
    }

    bool element(Node * parent, Scope scope, int depth) {
        if (depth > kDeepest) return false;
        const size_t cut = s_.find_first_of(" \t\r\n/>", ++i_);
        if (cut == std::string::npos) return false;
        const std::string name = s_.substr(i_, cut - i_);
        i_ = cut;
        bool closed = false;
        if (name.empty() || !attributes(&scope, &closed)) return false;
        Node n;
        const size_t colon = name.find(':');
        const auto ns = scope.find(colon == std::string::npos ? "" : name.substr(0, colon));
        n.name = colon == std::string::npos ? name : name.substr(colon + 1);
        if (ns != scope.end()) n.space = ns->second;
        if (!closed && !content(&n, scope, name, depth)) return false;
        parent->children.push_back(std::move(n));
        return true;
    }

    // 读到标签结束。值里可以有 >，所以要按引号读
    bool attributes(Scope * scope, bool * closed) {
        for (;;) {
            i_ = s_.find_first_not_of(kBlank, i_);
            if (i_ == std::string::npos) return false;
            if (s_[i_] == '>') { i_++; return true; }
            if (at("/>")) { i_ += 2; *closed = true; return true; }
            const size_t eq = s_.find('=', i_), q = eq == std::string::npos ? eq : s_.find_first_not_of(kBlank, eq + 1);
            if (q == std::string::npos || (s_[q] != '"' && s_[q] != '\'')) return false;
            const size_t end = s_.find(s_[q], q + 1);
            if (end == std::string::npos) return false;
            const std::string key = trimmed(s_.substr(i_, eq - i_));
            if (key == "xmlns") (*scope)[""] = unescape(s_.substr(q + 1, end - q - 1));
            else if (key.compare(0, 6, "xmlns:") == 0) (*scope)[key.substr(6)] = unescape(s_.substr(q + 1, end - q - 1));
            i_ = end + 1;
        }
    }

    bool skip(const char * to) {
        const size_t end = s_.find(to, i_);
        if (end == std::string::npos) return false;
        i_ = end + std::char_traits<char>::length(to);
        return true;
    }

    const std::string & s_;
    size_t i_ = 0;
};

std::string path_of(const std::string & href) {
    const size_t scheme = href.find("://");
    if (scheme == std::string::npos) return href;
    const size_t slash = href.find('/', scheme + 3);
    return slash == std::string::npos ? "/" : href.substr(slash);
}

std::string decoded(const std::string & s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            o += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else o += s[i];
    }
    return o;
}

int code_of(const std::string & status) {   // “HTTP/1.1 200 OK”
    const size_t at = status.find(' ');
    return at == std::string::npos ? 0 : std::atoi(status.c_str() + at);
}

class WebDav final : public Store {
public:
    explicit WebDav(Http http) : http_(std::move(http)) {}

    Result list(std::vector<Entry> * out) override {
        out->clear();
        const HttpResponse r = send("PROPFIND", {}, true, "<?xml version=\"1.0\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getetag/>"
                                                          "<d:getlastmodified/><d:getcontentlength/></d:prop></d:propfind>", {{"Depth", "1"}, {"Content-Type", "application/xml"}});
        if (r.status == 404) return {};
        if (r.status != 207) return failed(r, true);
        Node root;
        if (!Xml(r.body).parse(&root) || root.space != "DAV:" || root.name != "multistatus") return {Error::BadAddress, "not_multistatus", 0};
        struct Item { std::string path; bool dir; std::string version; };
        std::vector<Item> items;
        for (const auto & e : root.children) {
            if (e.space != "DAV:" || e.name != "response") continue;
            const int whole = code_of(e.text_of("status"));
            if (whole >= 300) return {Error::Other, "partial_list", 0};   // 少了哪一项说不清，不能当成完整的列表
            Item item{path_of(trimmed(e.text_of("href"))), false, {}};
            for (const auto & p : e.children) {
                if (p.space != "DAV:" || p.name != "propstat" || code_of(p.text_of("status")) != 200) continue;
                const Node * prop = p.child("prop");
                if (!prop) continue;
                if (const Node * type = prop->child("resourcetype")) item.dir = type->child("collection") != nullptr;
                item.version = trimmed(prop->text_of("getetag"));
                const std::string when = trimmed(prop->text_of("getlastmodified")), size = trimmed(prop->text_of("getcontentlength"));
                if (item.version.empty() && !when.empty()) item.version = when + "/" + size;
            }
            items.push_back(std::move(item));
        }
        // 有的服务给目录的 href 不带末尾的斜杠，同一段的编码写法也可能前后不同，所以还原后再比
        const auto plain = [&](const Item & i) {
            std::string p = decoded(i.path);
            if (i.dir && (p.empty() || p.back() != '/')) p += '/';
            return p;
        };
        std::optional<std::string> base;
        for (const auto & i : items) if (std::string p = plain(i); i.dir && (!base || p.size() < base->size())) base = std::move(p);
        if (!base) return {Error::Other, "no_directory", 0};
        for (const auto & i : items) {
            const std::string path = plain(i);
            if (i.dir || path.compare(0, base->size(), *base) != 0) continue;
            const std::string name = path.substr(base->size());
            if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos) continue;   // 只取直接子项
            out->push_back({name, i.version});
        }
        return {};
    }

    Result get(const std::string & name, std::string * data) override {
        const HttpResponse r = send("GET", {name}, false);
        if (r.status != 200) return failed(r);
        *data = r.body;
        return {};
    }

    Result put(const std::string & name, const std::string & data) override {
        HttpResponse r = send("PUT", {name}, false, data);
        if (r.status == 409 || r.status == 404) {   // 目录还没有，两种都有服务在用
            const HttpResponse made = send("MKCOL", {}, true);
            if (made.status == 409) return {Error::NotFound, "no_parent", 0};
            if ((made.status < 200 || made.status >= 300) && made.status != 405) return failed(made);   // 405 是已经有了
            r = send("PUT", {name}, false, data);
        }
        return r.status >= 200 && r.status < 300 ? Result{} : failed(r);
    }

    Result remove(const std::string & name) override {
        const HttpResponse r = send("DELETE", {name}, false);
        if (r.status == 404) return {};
        return r.status >= 200 && r.status < 300 ? Result{} : failed(r);
    }

private:
    HttpResponse send(const char * method, std::vector<std::string> path, bool directory, std::string body = {},
                      std::vector<std::pair<std::string, std::string>> headers = {}) {
        return http_({method, std::move(path), directory, std::move(headers), std::move(body)});
    }

    static std::string lower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        return s;
    }

    static std::string header(const HttpResponse & r, const std::string & name) {
        for (const auto & [k, v] : r.headers) if (lower(k) == name) return v;
        return {};
    }

    static Result failed(const HttpResponse & r, bool listing = false) {
        const std::string detail = "http_" + std::to_string(r.status);
        if (r.status == 0) return {r.error == Error::None ? Error::Network : r.error, "no_response", 0};
        switch (r.status) {
            case 401: {
                const std::string ways = lower(header(r, "www-authenticate"));
                const bool basic = ways.empty() || ways.find("basic") != std::string::npos;
                return {basic ? Error::Auth : Error::Unsupported, detail, 0};
            }
            case 403: return {Error::Forbidden, detail, 0};
            case 404: return {Error::NotFound, detail, 0};
            case 429:
            case 503: return {Error::Busy, detail, static_cast<int>(std::clamp(std::strtol(header(r, "retry-after").c_str(), nullptr, 10), 0L, 24L * 3600))};
            case 507: return {Error::Full, detail, 0};
            default: return {(listing && r.status < 500) || r.status == 501 ? Error::BadAddress : Error::Other, detail, 0};
        }
    }

    Http http_;
};

}  // namespace

std::unique_ptr<Store> open_webdav(Http http) { return std::make_unique<WebDav>(std::move(http)); }

}  // namespace suzu::input::sync::remote
