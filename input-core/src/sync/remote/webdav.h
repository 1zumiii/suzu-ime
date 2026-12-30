// WebDAV 适配器（ime-303）。各家服务走同一份，不按服务分支
#pragma once

#include <memory>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote {

std::unique_ptr<Store> open_webdav(Http http);

}  // namespace suzu::input::sync::remote
