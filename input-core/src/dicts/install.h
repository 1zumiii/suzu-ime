// 用户导入词库（ime-151）：读入配置之前的准备，三端共用。
#pragma once
#include <string>

namespace suzu::input::dicts {

// 恢复上次中途退出留下的状态；启用状态变了就装上新的一份，并返回 true
bool prepare(const std::string & user_dir);

}  // namespace suzu::input::dicts
