// 仅供测试：给正常的 WebDAV 适配器套上各种毛病，核对通用测试抓得到。
#pragma once

#include <memory>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote::testing {

enum class Bug {
    IgnoresPartial,    // 207 里有失败的项也当成功
    FixedPrefix,       // 只认 d: 前缀
    NoDirectoryFlag,   // MKCOL 不带 directory
    LeaksBody,         // 把服务端原文写进 detail
    TrustsHref,        // 取 href 的最后一段当文件名，不看在不在目录里
    NoMkcol,           // 上级目录不存在时不建
    RemoveMissing,     // 删除不存在的文件算失败
    ConstantVersion,   // 版本一直不变
    MissingIsEmpty,    // 读不存在的文件返回空内容
    HidesPutError,     // PUT 返回 500 也当成功
    Retries,           // 出错时自己重试
    ListsSelf,         // 把目录自身也列出来
    TextBody,          // 读回时去掉回车
    NeedsLoginHeader,  // 401 不带 WWW-Authenticate 时当作登录方式不支持
    OnlyConflict,      // 只有 409 才去建目录
    ExactPrefix,       // 按原文比较 href，不管末尾的斜杠和编码写法
};

std::unique_ptr<Store> open_buggy(Http http, Bug bug);

}  // namespace suzu::input::sync::remote::testing
