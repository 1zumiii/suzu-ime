#include "remote/store_checks.h"

#include <algorithm>
#include <map>
#include <set>

#include "remote/dav_samples.h"

namespace suzu::input::sync::remote::testing {

namespace {

struct Checks {
    std::vector<std::string> failed;
    void operator()(bool ok, const std::string & what) { if (!ok) failed.push_back(what); }
};

std::map<std::string, std::string> names(const std::vector<Entry> & v) {
    std::map<std::string, std::string> m;
    for (const auto & e : v) m[e.name] = e.version;
    return m;
}

std::string all_bytes() {
    std::string s;
    for (int i = 0; i < 256; i++) s += static_cast<char>(i);
    return s + "\r\n\0\n" + s;
}

void check_operations(const Open & open, Checks & ok) {
    FakeDav dav;
    const auto store = open(dav.http());
    std::vector<Entry> list{{"stale", "1"}};
    ok(store->list(&list).error == Error::None && list.empty(), "目录不存在时返回空列表");
    std::string data = "stale";
    ok(store->get("a.bin", &data).error == Error::NotFound, "目录不存在时读文件返回 NotFound");
    ok(store->remove("a.bin").error == Error::None, "目录不存在时删除也算成功");

    ok(store->put("a.bin", "one").error == Error::None, "目录不存在时先建好再写");
    ok(dav.files.count("a.bin") && dav.files["a.bin"].data == "one", "写到了同步目录里");
    list.clear();
    ok(store->list(&list).error == Error::None && names(list).size() == 1 && names(list).count("a.bin"), "写入后能列出，不含目录自身");
    ok(store->get("a.bin", &data).error == Error::None && data == "one", "写入后能读回");

    const std::string raw = all_bytes();
    ok(store->put("raw-1_x.bin", raw).error == Error::None && store->get("raw-1_x.bin", &data).error == Error::None && data == raw,
       "任意字节原样读回");
    data = "stale";
    ok(store->put("empty.bin", "").error == Error::None && store->get("empty.bin", &data).error == Error::None && data.empty(), "0 字节原样读回");
    ok(store->list(&list).error == Error::None && names(list).size() == 3 && names(list).count("raw-1_x.bin") && names(list).count("empty.bin"),
       "编码过的文件名还原正确");

    const std::string before = names(list)["a.bin"];
    ok(store->put("a.bin", "two, longer").error == Error::None && store->get("a.bin", &data).error == Error::None && data == "two, longer",
       "覆盖后内容更新");
    ok(store->list(&list).error == Error::None && names(list).count("a.bin"), "覆盖后仍能列出");
    const std::string after = names(list)["a.bin"];
    ok(after != before || after.empty(), "内容大小变了，版本标识要么变化，要么为空");

    dav.fault = Fault::NoVersions;
    ok(store->list(&list).error == Error::None && names(list).size() == 3 && names(list)["a.bin"].empty(), "服务不给版本时留空");
    dav.fault = Fault::None;

    ok(store->get("missing.bin", &data).error == Error::NotFound, "读不存在的文件返回 NotFound");
    ok(store->remove("a.bin").error == Error::None && !dav.files.count("a.bin"), "删除");
    ok(store->remove("a.bin").error == Error::None, "再删一次也成功");
    ok(store->list(&list).error == Error::None && !names(list).count("a.bin"), "删除后不再列出");

    dav.absolute_href = true;
    ok(store->list(&list).error == Error::None && names(list).size() == 2, "href 是完整网址时也能认");
    for (const char * prefix : {"D", "", "lp1"}) {
        dav.prefix = prefix;
        ok(store->list(&list).error == Error::None && names(list).size() == 2, "按命名空间解析，前缀为“" + std::string(prefix) + "”");
    }

    bool flagged = !dav.requests.empty();
    for (const auto & r : dav.requests) if (r.directory != r.path.empty()) flagged = false;
    for (const auto & r : dav.requests) if ((r.method == "PROPFIND" || r.method == "MKCOL") && !r.directory) flagged = false;
    ok(flagged, "目录请求都带 directory 标记，文件请求都不带");
}

void check_missing_directory(const Open & open, Checks & ok) {
    FakeDav dav;
    const auto store = open(dav.http());
    std::string data;
    dav.fault = Fault::PutNotFound;
    ok(store->put("a.bin", "x").error == Error::None && store->get("a.bin", &data).error == Error::None && data == "x", "目录不存在时 PUT 返回 404：也先建好再写");
    FakeDav none;
    none.fault = Fault::NoParent;
    const Result r = open(none.http())->put("a.bin", "x");
    ok(r.error == Error::NotFound, "上级目录也不存在：返回 NotFound");
}

void check_errors(const Open & open, Checks & ok) {
    struct Case { Fault fault; Error want; const char * what; };
    for (const Case & c : {Case{Fault::WrongPassword, Error::Auth, "401"}, {Fault::OtherLogin, Error::Unsupported, "只支持 Digest"},
                           {Fault::NoPermission, Error::Forbidden, "403"}, {Fault::Untrusted, Error::Untrusted, "证书不可信"},
                           {Fault::Offline, Error::Network, "断网"}, {Fault::Cancelled, Error::Cancelled, "取消"},
                           {Fault::TooMany, Error::Busy, "429"}, {Fault::ServerError, Error::Other, "500"},
                           {Fault::BareLogin, Error::Auth, "401 不说登录方式"}, {Fault::ManyLogins, Error::Auth, "同时支持 Digest 和 Basic"},
                           {Fault::Unavailable, Error::Busy, "503"}}) {
        for (int op = 0; op < 4; op++) {
            FakeDav dav;
            dav.exists = true;
            dav.files["a.bin"] = {"old", 1};
            const auto store = open(dav.http());
            dav.fault = c.fault;
            std::vector<Entry> list;
            std::string data;
            const Result r = op == 0 ? store->list(&list) : op == 1 ? store->get("a.bin", &data) : op == 2 ? store->put("a.bin", "new") : store->remove("a.bin");
            const std::string where = std::string(c.what) + (op == 0 ? "，列出" : op == 1 ? "，读取" : op == 2 ? "，写入" : "，删除");
            ok(r.error == c.want, where + "：错误归类");
            bool clean = true;
            for (const char * s : kSecrets) clean = clean && r.detail.find(s) == std::string::npos;
            ok(clean, where + "：detail 里没有地址和服务端原文");
            ok(r.retry_after_s == (c.want == Error::Busy ? 120 : 0), where + "：retry_after_s");
            ok(dav.requests.size() <= 1, where + "：不重试");
        }
    }
    FakeDav dav;
    dav.exists = true;
    const auto store = open(dav.http());
    std::vector<Entry> list;
    dav.fault = Fault::TooManySilent;
    Result r = store->list(&list);
    ok(r.error == Error::Busy && r.retry_after_s == 0, "429 没说等多久时为 0");
    dav.fault = Fault::NotDav;
    ok(store->list(&list).error == Error::BadAddress, "能连上但不是这种服务");
    dav.fault = Fault::Full;
    ok(store->put("a.bin", "x").error == Error::Full, "空间不足");
    dav.fault = Fault::PutThenError;
    ok(store->put("b.bin", "x").error == Error::Other, "写入后返回 500：照实报告失败");
    dav.fault = Fault::PutLost;
    ok(store->put("c.bin", "x").error == Error::Network, "写入后没收到响应：照实报告失败");
    dav.fault = Fault::None;
    std::string data;
    ok(store->get("b.bin", &data).error == Error::None && data == "x", "写入后返回 500：随后能读到");
}

void check_lists(const Open & open, Checks & ok) {
    FakeDav dav;
    dav.exists = true;
    dav.files = {{"a.bin", {"1", 1}}, {"b.bin", {"2", 2}}};
    const auto store = open(dav.http());
    std::vector<Entry> list;
    std::string data;
    for (const auto & [fault, what] : std::map<Fault, std::string>{{Fault::ListPartial, "207 有一项失败"}, {Fault::ListDenied, "207 里目录自身失败"},
                                                                   {Fault::ListTruncated, "207 的内容不完整"}}) {
        dav.fault = fault;
        ok(store->list(&list).error != Error::None, what + "：不能当成功");
    }
    dav.fault = Fault::ListHides;
    dav.hidden = {"b.bin"};
    ok(store->list(&list).error == Error::None && names(list).size() == 1, "列表漏项：照实列出");
    ok(store->get("b.bin", &data).error == Error::None && data == "2", "列表漏项：按文件名仍能读到");
    dav.fault = Fault::ListEscapes;
    const Result r = store->list(&list);
    std::set<std::string> got;
    for (const auto & e : list) got.insert(e.name);
    ok(r.error == Error::None && got == std::set<std::string>{"a.bin", "b.bin"}, "越界的 href：只取直接子项");
    dav.fault = Fault::BareDirectory;
    ok(store->list(&list).error == Error::None && names(list).size() == 2, "目录的 href 没有末尾的斜杠、编码写法不同时也能列出");
}

}  // namespace

std::vector<std::string> check_store(const Open & open) {
    Checks ok;
    check_operations(open, ok);
    check_missing_directory(open, ok);
    check_errors(open, ok);
    check_lists(open, ok);
    return ok.failed;
}

std::vector<std::string> check_dav_listings(const Open & open) {
    Checks ok;
    for (const auto & s : kDavSamples) {
        const auto store = open([&](const HttpRequest &) {
            HttpResponse r;
            r.status = 207;
            r.body = s.body;
            return r;
        });
        std::vector<Entry> list;
        const Result r = store->list(&list);
        const auto got = names(list);
        std::set<std::string> want(s.names.begin(), s.names.end()), have;
        for (const auto & [name, version] : got) have.insert(name);
        ok(r.error == s.want, std::string(s.what) + "：结果");
        if (s.want != Error::None) continue;
        ok(have == want, std::string(s.what) + "：文件名");
        ok(std::all_of(got.begin(), got.end(), [](const auto & e) { return !e.second.empty(); }), std::string(s.what) + "：版本标识");
    }
    return ok.failed;
}

}  // namespace suzu::input::sync::remote::testing
