// 时钟与随机数：业务层只从这里取时间，测试里可以换成固定值。
#pragma once
#include <cstdint>
#include <functional>

namespace suzu::logic {

int64_t now_sec();          // 秒级 Unix 时间（Lua 的 os.time()）
double now_ms();            // 单调时钟毫秒，只用来算耗时
double random_unit();       // [0, 1) 均匀分布（Lua 的 math.random()）
uint32_t random_u16();      // [0, 0xffff]

// 测试用：替换时钟与随机数；传空函数恢复默认
void set_clock_for_test(std::function<int64_t()> sec);
void set_random_for_test(std::function<double()> unit);

}  // namespace suzu::logic
