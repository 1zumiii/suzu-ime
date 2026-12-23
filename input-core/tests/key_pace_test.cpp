#include "backend/key_pace.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "第 %d 行检查失败：%s\n", __LINE__, #cond); g_failures++; } } while (0)

// 按键排队时先不等模型；开始以后打得比排序快就一直不等，慢下来再恢复
int main() {
    using suzu::input::KeyPace;
    using Ms = std::chrono::milliseconds;
    const KeyPace::Time t0 = std::chrono::steady_clock::now();
    KeyPace p;
    CHECK(!p.arrive(t0, Ms(0)));
    p.ranked(Ms(120));
    CHECK(!p.arrive(t0 + Ms(60), Ms(0)));              // 前端没有报告：每一键照常等模型
    CHECK(!p.arrive(t0 + Ms(120), Ms(20)));
    CHECK(p.arrive(t0 + Ms(240), Ms(60)));
    CHECK(p.arrive(t0 + Ms(260), Ms(0)));              // 不等模型就跟上了，但手速仍比排序快
    CHECK(p.settle() == Ms(120));
    CHECK(!p.arrive(t0 + Ms(400), Ms(0)));             // 慢下来
    CHECK(p.arrive(t0 + Ms(900), Ms(100)) && p.settle() == Ms(250));
    p.ranked(Ms(0));                                   // 上屏后从头打
    CHECK(!p.arrive(t0 + Ms(910), Ms(0)));
    return g_failures ? 1 : 0;
}
