// 业务层单测。用例取自 tests/lua 里不需要模型的部分，以及按 Lua 源码逐条核对的边界情况。
// 用法：suzu_logic_tests <临时目录>（目录会被清空重建）
#include "test_util.h"

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：suzu_logic_tests <临时目录>\n"); return 2; }
    t::init_root(argv[1]);
    for (auto & c : t::cases()) {
        t::g_case = c.name;
        c.fn();
    }
    std::printf("%d 项检查，%d 项失败\n", t::g_checks, t::g_failed);
    return t::g_failed == 0 ? 0 : 1;
}
