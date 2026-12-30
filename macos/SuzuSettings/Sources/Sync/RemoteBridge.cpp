#include "RemoteBridge.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sync/remote/adapters.h"
#include "sync/remote/probe.h"
#include "sync/remote/store.h"
#include "sync/remote/transfer.h"
#include "util/json_lite.h"

namespace sy = suzu::input::sync;
namespace remote = suzu::input::sync::remote;
namespace json = suzu::input::json;

struct SuzuRemoteResponse { remote::HttpResponse value; };
struct SuzuRemoteReply { std::string text; };

namespace {

remote::Error error_of(const std::string & name) {
    using E = remote::Error;
    if (name.empty()) return E::None;
    for (E e : {E::Auth, E::Forbidden, E::Unsupported, E::NotFound, E::BadAddress, E::Untrusted, E::Network, E::Full, E::Busy, E::Cancelled})
        if (name == remote::name_of(e)) return e;
    return E::Other;
}

remote::Http wrap(const SuzuRemoteHttp & http) {
    return [http](const remote::HttpRequest & r) {
        std::vector<const char *> path, headers;
        for (const auto & s : r.path) path.push_back(s.c_str());
        for (const auto & [k, v] : r.headers) { headers.push_back(k.c_str()); headers.push_back(v.c_str()); }
        const SuzuRemoteRequest q{r.method.c_str(), path.data(), path.size(), r.directory, headers.data(), r.headers.size(), r.body.data(), r.body.size()};
        SuzuRemoteResponse out;
        http.http(http.context, &q, &out);
        return std::move(out.value);
    };
}

class Core final : public remote::CorePort {
public:
    explicit Core(const SuzuRemoteCore & c) : c_(c) {}
    bool begin(const sy::Task & task, sy::Plan * out) override {
        SuzuRemoteReply r;
        return c_.begin(c_.context, sy::to_json(task).c_str(), &r) && sy::from_json(r.text, out);
    }
    sy::Step advance(uint64_t run, const sy::Report & report) override {
        SuzuRemoteReply r;
        c_.advance(c_.context, run, sy::to_json(report).c_str(), &r);
        sy::Step v;
        if (!sy::from_json(r.text, &v)) v.error = "interrupted";
        return v;
    }
    void end(uint64_t run, const std::string & error) override { c_.end(c_.context, run, error.c_str()); }

private:
    const SuzuRemoteCore c_;
};

std::string b(bool v) { return v ? "true" : "false"; }

char * copy(const std::string & s) {
    char * p = static_cast<char *>(std::malloc(s.size() + 1));
    if (!p) std::abort();
    std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

}  // namespace

void suzu_remote_response_set(SuzuRemoteResponse * r, int status, const char * error, const void * body, size_t size) {
    r->value.status = status;
    r->value.error = error_of(error);
    if (size) r->value.body.assign(static_cast<const char *>(body), size);
}

void suzu_remote_response_header(SuzuRemoteResponse * r, const char * name, const char * value) { r->value.headers.emplace_back(name, value); }

void suzu_remote_reply(SuzuRemoteReply * r, const char * text) { r->text = text; }

void suzu_remote_free(char * s) { std::free(s); }

char * suzu_remote_adapters(void) {
    static const char * kinds[] = {"url", "account", "password", "text"};
    std::string o;
    for (const auto & a : remote::adapters()) {
        std::string fields;
        for (const auto & f : a.fields)
            fields += std::string(fields.empty() ? "" : ",") + "{\"kind\":\"" + kinds[f.kind] + "\",\"key\":" + json::quote(f.key) + ",\"label\":" +
                      json::quote(f.label) + ",\"preset\":" + json::quote(f.preset) + ",\"help_url\":" + json::quote(f.help_url) + "}";
        o += std::string(o.empty() ? "" : ",") + "{\"id\":" + json::quote(a.id) + ",\"name\":" + json::quote(a.name) + ",\"fields\":[" + fields + "]}";
    }
    return copy("[" + o + "]");
}

char * suzu_remote_probe(const char * adapter, SuzuRemoteHttp http, const char * name) {
    const remote::Adapter * a = remote::find_adapter(adapter);
    if (!a) return copy(R"({"error":"unsupported","detail":"no_adapter","step":"list","left_over":false,"spaces":0})");
    const auto store = a->open({}, wrap(http));
    const remote::Probe p = remote::probe(*store, name, [&] { return http.cancelled(http.context); });
    const char * step = p.step == remote::Probe::Step::Write ? "write" : p.step == remote::Probe::Step::Read ? "read" : "list";
    return copy(std::string("{\"error\":\"") + remote::name_of(p.failure.error) + "\",\"detail\":" + json::quote(p.failure.detail) + ",\"step\":\"" + step +
                "\",\"left_over\":" + b(p.left_over) + ",\"spaces\":" + std::to_string(p.spaces.size()) + "}");
}

char * suzu_remote_run(const char * adapter, SuzuRemoteHttp http, SuzuRemoteCore core, const char * task, const char * server) {
    const remote::Adapter * a = remote::find_adapter(adapter);
    sy::Task t;
    if (!a || !sy::from_json(task, &t))
        return copy(R"({"ok":false,"busy":false,"moved":false,"failure":"unsupported","retry_after":0,"error":"","blocked":""})");
    const auto store = a->open({}, wrap(http));
    Core port(core);
    const remote::Outcome v = remote::run(*store, port, t, server, [&] { return http.cancelled(http.context); });
    std::string blocked;
    for (const auto & s : v.blocked) blocked += (blocked.empty() ? "" : "\n") + s;
    return copy("{\"ok\":" + b(v.ok) + ",\"busy\":" + b(v.busy) + ",\"moved\":" + b(v.moved) + ",\"failure\":\"" + remote::name_of(v.failure.error) +
                "\",\"retry_after\":" + std::to_string(v.failure.retry_after_s) + ",\"error\":" + json::quote(v.error) + ",\"blocked\":" +
                json::quote(blocked) + "}");
}

int suzu_remote_retry(const char * failure, int retry_after, int failures) {
    const remote::Retry r = remote::retry_after({error_of(failure), "", retry_after}, failures);
    return r.allowed ? r.wait_s : -1;
}
