// 方案工具单测：逐条对照原 Lua 源码的行为，外加效率检查（见 harness.h）。
// 用法：suzu_addons_tests <临时目录>（目录会被清空重建）
#include "test_util.h"

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：suzu_addons_tests <临时目录>\n"); return 2; }
    t::init_root(argv[1]);
    for (auto & c : t::cases()) {
        t::g_case = c.name;
        c.fn();
    }
    std::printf("%d 项检查，%d 项失败\n", t::g_checks, t::g_failed);
    return t::g_failed == 0 ? 0 : 1;
}
