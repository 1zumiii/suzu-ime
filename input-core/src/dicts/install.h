// 用户导入词库（ime-151）：读入配置之前的准备，三端共用。
#pragma once
#include <string>

namespace suzu::input::dicts {

// 恢复上次中途退出留下的状态；启用状态变了就装上新的一份；上次验证失败回滚过也要求完整检查。
// 返回 true 时，由 librime 部署的一端要做完整检查（librime 按秒比较修改时间，同一秒内写的补丁可能检测不到）
bool prepare(const std::string & user_dir);

// “下次部署做完整检查”的标记：验证失败回滚时设下，取走时返回是否有标记
void mark_full_check(const std::string & user_dir, const std::string & why);
bool consume_full_check(const std::string & user_dir);

}  // namespace suzu::input::dicts
