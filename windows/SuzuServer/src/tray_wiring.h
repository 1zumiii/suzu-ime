#pragma once

#include <functional>
#include <string>

#include "tray_icon.h"

namespace suzu::win::server {

class ControlDispatcher;
class CoreBridge;
class CoreQueue;

TrayCallbacks BuildTrayCallbacks(CoreQueue& core_queue,
                                 CoreBridge& core_bridge,
                                 ControlDispatcher& dispatcher,
                                 const std::wstring& settings_exe,
                                 const std::wstring& user_dir,
                                 std::function<void()> on_session_end);

}  // namespace suzu::win::server
