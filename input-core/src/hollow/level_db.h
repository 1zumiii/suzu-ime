// 只读地读出一个 LevelDB 目录的全部内容，用来导入旧用户词库。不加锁，不改动目录里的任何文件。
#pragma once
#include <map>
#include <optional>
#include <string>

namespace suzu::input::hollow {

struct LevelDbRows {
    std::map<std::string, std::string> rows;
    bool damaged = false;          // 有文件缺失或校验不过，rows 是读得出的部分
    bool unreadable = false;       // 有文件在、但打不开（例如正被旧版本占用），过一会儿可能就读得到
};
// 目录里没有 LevelDB 的文件，或一份都读不出来时为空
std::optional<LevelDbRows> read_level_db(const std::string & dir);

// Snappy 解压；数据有误时为空
std::optional<std::string> unsnap(const std::string & in);

}  // namespace suzu::input::hollow
