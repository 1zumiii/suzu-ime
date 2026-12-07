// 方案工具单测：逐条对照原 Lua 源码的行为，外加效率检查（见 harness.h）。
// 用法：suzu_addons_tests <临时目录> [用例名包含的文字]（目录会被清空重建；给了第二个参数就只跑名字含它的用例）
#include "test_util.h"

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：suzu_addons_tests <临时目录> [用例名包含的文字]\n"); return 2; }
    t::init_root(argv[1]);
    const std::string only = argc > 2 ? argv[2] : "";
    for (auto & c : t::cases()) {
        if (!only.empty() && std::string(c.name).find(only) == std::string::npos) continue;
        t::g_case = c.name;
        c.fn();
    }
    std::printf("%d 项检查，%d 项失败\n", t::g_checks, t::g_failed);
    return t::g_failed == 0 ? 0 : 1;
}
