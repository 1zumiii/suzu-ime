// 业务层的共用状态：同一进程里所有会话共用一份，新旧引擎也用同一份。
#pragma once
#include "logic/host.h"
#include "logic/shared.h"

namespace suzu::input::native {

inline logic::SessionState & global_state() {
    static logic::SessionState s;
    return s;
}

}  // namespace suzu::input::native
