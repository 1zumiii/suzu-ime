// 用户目录里的 installation.yaml：这台设备的同步 id、同步目录，格式沿用 Rime。旧引擎写的文件原样接着用。
#pragma once
#include <string>

namespace suzu::input::settings {

// 没有就建一份（生成随机的 id），已有的保留 id、同步目录和用户加的其他项，只更新版本。版本没变时不写
bool ensure_installation(const std::string & user_dir, const std::string & name, const std::string & code_name, const std::string & version);

// 把用户目录顶层的 *.yaml、*.txt 备份到 <同步目录>/<本机 id>/。backup_config_files 为 false 时不做
void backup_config_files(const std::string & user_dir);

}  // namespace suzu::input::settings
