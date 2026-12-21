// Rime 上屏记录的辅助：Suzu 在 Rime 的上屏流程之外上屏或清空组合时，补上 Rime 组件需要的上屏通知。
// 与 rime_cxx.cpp 一样直接用 librime 的 C++ 接口，只给包含 Rime 头文件的源文件用。
#pragma once
#include <rime/common.h>
#include <rime/context.h>

#include <vector>

namespace suzu::input::native {

// ascii_composer 记着打过的原始按键，短按 Shift 上屏英文时上屏的是它，只在上屏通知里清零。
// 组合不经上屏通知就变空时（Suzu 自己上屏的候选、清空组合），补发一次空的上屏通知，
// 否则下次 Shift 会把上一段的按键连同这次的一起上屏（ime-231）。返回的连接随会话断开
std::vector<rime::connection> watch_key_ledger(rime::Context * c);

// 正在补发空的上屏通知：Suzu 的上屏钩子不跑
bool key_ledger_resetting();

}  // namespace suzu::input::native
