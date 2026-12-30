// 同步目录里文件的读写，核心与搬运模块共用（ime-303）。
#pragma once

#include <filesystem>
#include <string>

namespace suzu::input::sync::folder {

namespace fs = std::filesystem;

bool read_file(const fs::path & p, std::string * out);
// 先写临时文件、刷到盘上再改名。secret：只有当前用户能读
bool write_file(const fs::path & p, const std::string & data, bool secret = false);

}  // namespace suzu::input::sync::folder
