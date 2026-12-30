#include "remote/fake_dav.h"

#include <algorithm>

namespace suzu::input::sync::remote::testing {

namespace {

constexpr char kRoot[] = "/remote.php/dav/files/alice/Suzu%20%E5%90%8C%E6%AD%A5/";   // “Suzu 同步”

HttpResponse reply(int status, std::string body = {}, std::vector<std::pair<std::string, std::string>> headers = {}) {
    HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    r.headers = std::move(headers);
    return r;
}

HttpResponse broken(Error e) {
    HttpResponse r;
    r.error = e;
    return r;
}

// 真服务会把一些不必编码的字符也编码，大小写也不一定
std::string encoded(const std::string & s) {
    static const char * hex = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) o += static_cast<char>(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

}  // namespace

int FakeDav::count(const std::string & method) const {
    return static_cast<int>(std::count_if(requests.begin(), requests.end(), [&](const auto & r) { return r.method == method; }));
}

Http FakeDav::http() {
    return [this](const HttpRequest & r) {
        requests.push_back(r);
        return handle(r);
    };
}

HttpResponse FakeDav::listing() const {
    const std::string p = prefix.empty() ? "" : prefix + ":", ns = prefix.empty() ? "xmlns" : "xmlns:" + prefix;
    const std::string base = (absolute_href ? "https://dav.example.com" : "") + std::string(kRoot);
    const auto item = [&](const std::string & href, const std::string & props, const char * status) {
        return "<" + p + "response><" + p + "href>" + href + "</" + p + "href><" + p + "propstat><" + p + "prop>" + props + "</" + p +
               "prop><" + p + "status>HTTP/1.1 " + status + "</" + p + "status></" + p + "propstat></" + p + "response>\n";
    };
    const std::string dir = "<" + p + "resourcetype><" + p + "collection/></" + p + "resourcetype>";
    std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<" + p + "multistatus " + ns + "=\"DAV:\">\n";
    x += fault == Fault::ListDenied ? "<" + p + "response><" + p + "href>" + base + "</" + p + "href><" + p + "status>HTTP/1.1 403 Forbidden</" +
                                          p + "status></" + p + "response>"
        : fault == Fault::BareDirectory ? item("/remote.php/dav/files/%61lice/Suzu%20%e5%90%8c%e6%ad%a5", dir, "200 OK")
                                    : item(base, dir, "200 OK");
    for (const auto & [name, f] : files) {
        if (fault == Fault::ListHides && std::find(hidden.begin(), hidden.end(), name) != hidden.end()) continue;
        std::string props = "<" + p + "resourcetype/>";
        if (fault != Fault::NoVersions)
            props += "<" + p + "getetag>&quot;r" + std::to_string(f.revision) + "&quot;</" + p + "getetag><" + p + "getcontentlength>" +
                     std::to_string(f.data.size()) + "</" + p + "getcontentlength>";
        x += item(base + encoded(name), props, "200 OK");
    }
    if (fault == Fault::ListPartial)
        x += "<" + p + "response><" + p + "href>" + base + "lost.bin</" + p + "href><" + p + "status>HTTP/1.1 500 Internal Server Error</" + p +
             "status></" + p + "response>";
    if (fault == Fault::ListEscapes)
        for (const char * href : {"/remote.php/dav/files/alice/outside.bin", "/remote.php/dav/files/alice/Suzu%20%E5%90%8C%E6%AD%A5/sub/deep.bin",
                                  "/remote.php/dav/files/alice/Suzu%20%E5%90%8C%E6%AD%A5/%2e%2e/dots.bin",
                                  "/remote.php/dav/files/alice/Suzu%20%E5%90%8C%E6%AD%A5/a%2Fslash.bin",
                                  "https://evil.example.net/other.bin"})
            x += item(href, "<" + p + "resourcetype/>", "200 OK");
    if (fault != Fault::ListTruncated) x += "</" + p + "multistatus>";
    return reply(207, x, {{"Content-Type", "application/xml; charset=utf-8"}});
}

HttpResponse FakeDav::handle(const HttpRequest & r) {
    const std::string noise = "Error at https://dav.example.com" + std::string(kRoot) + " /home/alice/data stack trace";
    switch (fault) {
        case Fault::WrongPassword: return reply(401, noise, {{"WWW-Authenticate", "Basic realm=\"dav.example.com\""}});
        case Fault::OtherLogin: return reply(401, noise, {{"www-authenticate", "Digest realm=\"dav.example.com\", nonce=\"x\""}});
        case Fault::NoPermission: return reply(403, noise);
        case Fault::NotDav: return r.method == "GET" ? reply(200, "<html>dav.example.com</html>") : reply(405, "<html>dav.example.com</html>");
        case Fault::Untrusted: return broken(Error::Untrusted);
        case Fault::Offline: return broken(Error::Network);
        case Fault::Cancelled: return broken(Error::Cancelled);
        case Fault::TooMany: return reply(429, noise, {{"retry-after", "120"}});
        case Fault::TooManySilent: return reply(429, noise);
        case Fault::ServerError: return reply(500, noise);
        case Fault::BareLogin: return reply(401, noise);
        case Fault::ManyLogins: return reply(401, noise, {{"Www-Authenticate", "Digest realm=\"x\", basic realm=\"x\""}});
        case Fault::Unavailable: return reply(503, noise, {{"Retry-After", "120"}});
        default: break;
    }
    const bool root = r.path.empty();
    if (root != r.directory) return reply(301, noise, {{"Location", std::string("https://dav.example.com") + kRoot}});   // 目录请求要带末尾的斜杠
    if (r.method == "PROPFIND") {
        const bool one = std::any_of(r.headers.begin(), r.headers.end(), [](const auto & h) {
            std::string k = h.first;
            std::transform(k.begin(), k.end(), k.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
            return k == "depth" && h.second == "1";
        });
        if (!one) return reply(400, noise);      // 只接受 Depth: 1
        return exists ? listing() : reply(404, noise);
    }
    if (r.method == "MKCOL") {
        if (exists) return reply(405, noise);
        if (fault == Fault::NoParent) return reply(409, noise);
        exists = true;
        return reply(201);
    }
    if (root || r.path.size() != 1) return reply(405, noise);
    const std::string & name = r.path[0];
    if (r.method == "PUT") {
        if (!exists) return reply(fault == Fault::PutNotFound ? 404 : 409, noise);   // 上级目录不存在
        if (fault == Fault::Full) return reply(507, noise);
        const bool had = files.count(name) > 0;
        files[name] = {fault == Fault::PutTruncated ? r.body.substr(0, r.body.size() / 2) : r.body, ++revision_};
        if (fault == Fault::PutThenError) return reply(500, noise);
        if (fault == Fault::PutLost) return broken(Error::Network);
        return reply(had ? 204 : 201);
    }
    const auto it = files.find(name);
    if (it == files.end()) return reply(404, noise);
    if (r.method == "GET") return fault == Fault::GetFails ? reply(500, noise) : reply(200, it->second.data);
    if (r.method == "DELETE") {
        files.erase(it);
        return reply(204);
    }
    return reply(405, noise);
}

}  // namespace suzu::input::sync::remote::testing
