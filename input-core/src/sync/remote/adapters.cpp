#include "sync/remote/adapters.h"

#include "sync/remote/webdav.h"

namespace suzu::input::sync::remote {

const std::vector<Adapter> & adapters() {
    using F = Field;
    static const auto webdav = [](const std::map<std::string, std::string> &, Http http) { return open_webdav(std::move(http)); };
    static const std::vector<Adapter> all = {
        {"webdav", "WebDAV",
         {{F::Url, "url", "地址", "", ""}, {F::Account, "account", "账号", "", ""}, {F::Password, "password", "密码", "", ""}}, webdav},
    };
    return all;
}

const Adapter * find_adapter(const std::string & id) {
    for (const auto & a : adapters()) if (a.id == id) return &a;
    return nullptr;
}

}  // namespace suzu::input::sync::remote
