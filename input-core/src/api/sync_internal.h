// SuzuSync 的定义，供 sync_api.cpp（蓝牙）与 offline_sync_api.cpp（离线）共用。
#pragma once

#include <memory>
#include <string>

#include "sync/folder_sync.h"
#include "sync/service.h"
#include "suzu_core.h"

struct SuzuSync {
    std::shared_ptr<suzu::input::sync::SessionGate> gate;   // 两种同步同一时间只有一个合并词库
    std::unique_ptr<suzu::input::sync::Host> host;
    std::unique_ptr<suzu::input::sync::Service> service;
    std::unique_ptr<suzu::input::sync::FolderHost> folder_host;
    std::unique_ptr<suzu::input::sync::FolderSync> folder;
};

namespace suzu::input::sync {
void open_offline(SuzuSync * s, SuzuCore * core, const HelloInfo & me, FolderSync::Emit emit);
}
