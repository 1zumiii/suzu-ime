#pragma once

#include <string>

// 换上新版：安装程序在旧服务还运行时把新文件解压到 <安装目录>\next，停掉服务后用改名整个换上。
// 同一卷上改名不复制数据，服务只需要停一小会儿。
namespace suzu::win::setup {

// 把 <dir>\next 下的每一项换到 <dir> 下，被换下的移到 <dir>\prev.N。不在 next 里的（例如 tip\）不动。
// 整个目录改不了名时（有程序开着里面的文件）逐个文件换。任何一步失败就按原样退回，返回 false。
bool SwapInNext(const std::wstring& install_dir);

// 删掉换下的旧文件与 next。删不掉的（仍被占用）留到下次安装。
void CleanSwapLeftovers(const std::wstring& install_dir);

}  // namespace suzu::win::setup
