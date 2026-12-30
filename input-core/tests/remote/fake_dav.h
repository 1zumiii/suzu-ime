// 供测试用的假 HTTP 服务：内存里的一个 WebDAV 目录，能按需要表现出各种异常。
// 适配器拿到的 Http 就是 FakeDav::http()，不联网，也不需要账号。
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote::testing {

// 服务器之后的表现，直到换成别的
enum class Fault {
    None,
    WrongPassword,    // 401，支持 Basic
    OtherLogin,       // 401，只支持 Digest
    NoPermission,     // 403
    NotDav,           // 能连上，但只是个普通网站
    Untrusted,        // 平台代码报告证书不可信，没有响应
    Offline,          // 平台代码报告断网，没有响应
    Cancelled,
    Full,             // 507
    TooMany,          // 429，Retry-After: 120
    TooManySilent,    // 429，不说等多久
    ServerError,      // 500，正文里带着地址和内部信息
    PutThenError,     // PUT 已写入，却返回 500
    PutLost,          // PUT 已写入，响应没收到
    PutTruncated,     // PUT 返回成功，只写了一半
    GetFails,         // GET 返回 500，其余正常
    ListPartial,      // 207，但有一项是 500
    ListDenied,       // 207，但目录自身是 403
    ListHides,        // 列表漏掉 hidden 里的文件
    ListEscapes,      // 列表里混着目录之外和下一级的 href
    ListTruncated,    // 207 的 XML 不完整
    NoVersions,       // 列表里没有 ETag、修改时间和大小
    BareLogin,        // 401，不带 WWW-Authenticate（OpenList 密码不对时）
    ManyLogins,       // 401，Digest 和 Basic 都支持
    NoParent,         // 同步目录的上级也不存在，MKCOL 返回 409
    PutNotFound,      // 同步目录不存在时 PUT 返回 404，有的服务不用 409
    Unavailable,      // 503，Retry-After: 120。坚果云请求过多时
    BareDirectory,    // 列表里目录自身的 href 没有末尾的斜杠，编码的写法也与文件的不同
};

class FakeDav {
public:
    struct File { std::string data; int revision = 0; };

    Http http();
    Fault fault = Fault::None;
    bool exists = false;                     // 同步目录建好了没有
    std::map<std::string, File> files;
    std::vector<std::string> hidden;
    std::vector<HttpRequest> requests;       // 收到过的全部请求
    std::string prefix = "d";                // 列表里 DAV: 用的前缀，空为默认命名空间
    bool absolute_href = false;              // href 写成完整网址

    int count(const std::string & method) const;

private:
    HttpResponse handle(const HttpRequest & r);
    HttpResponse listing() const;
    int revision_ = 0;
};

// 出现在服务端原文与网址里、不能进 Result::detail 的字样
inline constexpr const char * kSecrets[] = {"dav.example.com", "/home/alice", "stack trace"};

}  // namespace suzu::input::sync::remote::testing
