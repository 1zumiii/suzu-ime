// 任何适配器都能跑的通用测试（ime-303）。写好适配器后照 remote_store_test.cpp 的样子接上即可，不需要真实账号。
// 返回没通过的项，全部通过时为空。
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "remote/fake_dav.h"
#include "sync/remote/store.h"

namespace suzu::input::sync::remote::testing {

using Open = std::function<std::unique_ptr<Store>(Http http)>;

// 四个操作、错误归类、目录标记和列表里的各种异常。服务由 FakeDav 扮演
std::vector<std::string> check_store(const Open & open);
// WebDAV 适配器另外要过的：几种常见服务的目录列表
std::vector<std::string> check_dav_listings(const Open & open);

}  // namespace suzu::input::sync::remote::testing
