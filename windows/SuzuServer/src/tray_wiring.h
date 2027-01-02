#pragma once

#include <functional>
#include <string>

#include "input_menu_service.h"
#include "tray_icon.h"

namespace suzu::win::server {

class ControlDispatcher;
class CoreBridge;
class CoreQueue;

InputMenuBackend MakeServerMenuBackend(CoreQueue& core_queue,
                                       CoreBridge& core_bridge,
                                       ControlDispatcher& dispatcher,
                                       const std::wstring& settings_exe,
                                       const std::wstring& user_dir);

TrayCallbacks BuildTrayCallbacks(InputMenuService& menu_service,
                                 const std::wstring& settings_exe,
                                 std::function<void()> on_session_end);

}  // namespace suzu::win::server
