// 远端存储的接口（ime-303）。适配器只写一次，三端共用：把“列出、读取、写入、删除”翻译成具体服务的 HTTP 请求，
// 请求由各端的平台代码发出。加密、合并、重试、登录、地址检查和界面都不归适配器管。
//
// 写适配器时：
//   - 文件名只含小写字母、数字、-、_ 和 .，不会是空名、. 或 ..。内容是加密后的二进制，上限 64 MB
//   - 四个操作都是阻塞调用，在后台串行执行。不重试、不缓存、不写文件、不弹提示
//   - 不认识的文件照常列出，由调用方忽略
//   - 接上 input-core/tests/remote/store_checks.h 的通用测试就能检查，不需要真实账号
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace suzu::input::sync::remote {

enum class Error {
    None,
    Auth,         // 账号或密码不对
    Forbidden,    // 登录成功，但没有这个目录的权限
    Unsupported,  // 服务要求的登录方式我们不支持
    NotFound,     // 文件不存在
    BadAddress,   // 能连上，但不是这种服务
    Untrusted,    // 证书不可信，或跳转到了不允许的地址
    Network,      // 连不上、超时、中途断开
    Full,         // 空间不足
    Busy,         // 请求过于频繁
    Cancelled,
    Other,
};

struct Result {
    Error error = Error::None;
    std::string detail;        // 只写自定的诊断代号，不拼地址、请求和服务端原文
    int retry_after_s = 0;     // Busy 时服务器要求等多久，没给就是 0
};

struct Entry {
    std::string name;
    std::string version;       // 只用来省掉重复下载。服务什么都不给时留空，每次都会重新下载
};

// 一个远端目录
class Store {
public:
    virtual ~Store() = default;
    virtual Result list(std::vector<Entry> * out) = 0;                            // 目录不存在时返回空列表
    virtual Result get(const std::string & name, std::string * data) = 0;
    virtual Result put(const std::string & name, const std::string & data) = 0;   // 新建或整份覆盖，目录不存在时先建好
    virtual Result remove(const std::string & name) = 0;                          // 本来就没有也算成功
};

// 平台代码实现。地址和账号由它加上，适配器看不到
struct HttpRequest {
    std::string method;
    std::vector<std::string> path;   // 相对同步目录的路径段，未编码
    bool directory = false;          // 目录请求，网址末尾带斜杠。PROPFIND 和 MKCOL 都要设
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
struct HttpResponse {
    int status = 0;                  // 0 表示没有收到响应，原因看 error
    Error error = Error::None;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
using Http = std::function<HttpResponse(const HttpRequest &)>;

// 要用户填的一项，界面按它自动生成
struct Field {
    enum Kind { Url, Account, Password, Text } kind = Text;
    std::string key, label;
    std::string preset;        // 预先填好的值
    std::string help_url;      // 例如去哪里生成应用密码
};

struct Adapter {
    std::string id, name;      // 例如 "webdav"、"WebDAV"
    std::vector<Field> fields;
    // options 只有 Text 类的值，地址、账号和密码不会传进来
    std::function<std::unique_ptr<Store>(const std::map<std::string, std::string> & options, Http http)> open;
};

}  // namespace suzu::input::sync::remote
