// 业务层（core/logic）的 Lua 绑定：rime/lua 下的薄壳脚本经 rime_llm.logic 调用。
// 两种 Lua 模块（桌面进程内 rime_llm、Android 客户端库 librime_llm.so）都在模块表里放一张 logic 表。
#pragma once

extern "C" {
#include <lua.h>
}

namespace suzu::lua {

// 把 logic 表压栈
void push_logic(lua_State * L);

}  // namespace suzu::lua
