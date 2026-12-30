// 远端存储接口的通用测试（ime-303）。正式的 WebDAV 适配器要全部通过，再逐个放进毛病，核对测试抓得到。
// 新写的适配器在 main 里照“WebDAV”那几行接上。
#include <cstdio>
#include <string>

#include "remote/buggy_dav.h"
#include "remote/store_checks.h"
#include "sync/remote/probe.h"
#include "sync/remote/webdav.h"

using namespace suzu::input::sync::remote;
using namespace suzu::input::sync::remote::testing;

namespace {

// 保存设置前的检查：每一步不通时说得出是哪一步，查完不留文件
int check_probe() {
    int failed = 0;
    const auto want = [&](bool ok, const char * what) {
        if (!ok) std::fprintf(stderr, "FAIL [保存前检查] %s\n", what), failed++;
    };
    using Step = Probe::Step;
    struct Case { Fault fault; Step step; Error error; const char * what; };
    for (const Case & c : {Case{Fault::WrongPassword, Step::List, Error::Auth, "密码不对"}, {Fault::NotDav, Step::List, Error::BadAddress, "不是 WebDAV"},
                           {Fault::Full, Step::Write, Error::Full, "空间不足"}, {Fault::GetFails, Step::Read, Error::Other, "读不回来"},
                           {Fault::PutTruncated, Step::Read, Error::Other, "读回的不一样"}, {Fault::NoParent, Step::Write, Error::NotFound, "上级目录不存在"}}) {
        FakeDav dav;
        dav.exists = c.fault != Fault::NoParent;
        dav.fault = c.fault;
        const Probe p = probe(*open_webdav(dav.http()), "suzu-check-1.tmp");
        want(!p.ok() && p.step == c.step && p.failure.error == c.error, c.what);
        dav.fault = Fault::None;
        want(dav.files.empty(), "没有通过时也不留文件");
    }
    FakeDav dav;
    want(probe(*open_webdav(dav.http()), "suzu-check-1.tmp").ok() && dav.exists && dav.files.empty(), "空目录通过，查完不留文件");
    dav.files["0123456789abcdef-0000000000000001.szsync"] = {"x", 1};
    dav.files["fedcba9876543210.moved"] = {"x", 1};
    const Probe found = probe(*open_webdav(dav.http()), "suzu-check-1.tmp");
    want(found.ok() && found.spaces == std::vector<std::string>{"0123456789abcdef"}, "认出已有的同步，只剩换码标记的不算");
    dav.fault = Fault::ListHides;
    dav.hidden = {"suzu-check-1.tmp"};
    want(probe(*open_webdav(dav.http()), "suzu-check-1.tmp").ok(), "列表有延迟不算失败");
    dav.fault = Fault::None;
    const Http http = dav.http();
    const Probe left = probe(*open_webdav([&](const HttpRequest & r) { return r.method == "DELETE" ? HttpResponse{500, Error::None, {}, {}} : http(r); }), "suzu-check-1.tmp");
    want(left.ok() && left.left_over, "清理失败单独提示");
    int asked = 0;
    want(probe(*open_webdav(http), "suzu-check-2.tmp", [&] { return ++asked > 1; }).failure.error == Error::Cancelled && !dav.files.count("suzu-check-2.tmp"), "取消后不再写入");
    return failed;
}

}  // namespace

int main() {
    int failed = check_probe();
    const auto report = [&](const char * who, const std::vector<std::string> & problems) {
        for (const auto & p : problems) std::fprintf(stderr, "FAIL [%s] %s\n", who, p.c_str());
        failed += static_cast<int>(problems.size());
    };
    report("WebDAV", check_store([](Http h) { return open_webdav(std::move(h)); }));
    report("WebDAV", check_dav_listings([](Http h) { return open_webdav(std::move(h)); }));

    // 嵌套再深也只是报错
    std::string deep;
    for (int i = 0; i < 200000; i++) deep += "<a>";
    std::vector<Entry> list;
    if (open_webdav([&](const HttpRequest &) { return HttpResponse{207, Error::None, {}, deep}; })->list(&list).error != Error::BadAddress) {
        std::fprintf(stderr, "FAIL 嵌套过深没有拒绝\n");
        failed++;
    }

    // 每种毛病都要被与它对应的那一项抓到，而不是碰巧别处失败
    struct Case { Bug bug; const char * caught_by; };
    for (const Case & c : {Case{Bug::IgnoresPartial, "207 有一项失败"}, {Bug::FixedPrefix, "按命名空间解析"}, {Bug::NoDirectoryFlag, "directory 标记"},
                           {Bug::LeaksBody, "detail 里没有"}, {Bug::TrustsHref, "越界的 href"}, {Bug::NoMkcol, "目录不存在时先建好再写"},
                           {Bug::RemoveMissing, "再删一次也成功"}, {Bug::ConstantVersion, "版本标识要么变化"}, {Bug::MissingIsEmpty, "读不存在的文件"},
                           {Bug::HidesPutError, "写入后返回 500：照实"}, {Bug::Retries, "不重试"}, {Bug::ListsSelf, "不含目录自身"},
                           {Bug::TextBody, "任意字节"}, {Bug::NeedsLoginHeader, "不说登录方式"}, {Bug::OnlyConflict, "PUT 返回 404"},
                           {Bug::ExactPrefix, "没有末尾的斜杠"}}) {
        bool caught = false;
        for (const auto & p : check_store([&](Http h) { return open_buggy(std::move(h), c.bug); })) caught = caught || p.find(c.caught_by) != std::string::npos;
        if (!caught) {
            std::fprintf(stderr, "FAIL 通用测试没有抓到：%s\n", c.caught_by);
            failed++;
        }
    }
    std::printf("remote_store_test: %d failed\n", failed);
    return failed ? 1 : 0;
}
