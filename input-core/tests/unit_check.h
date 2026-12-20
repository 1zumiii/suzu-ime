// suzu_core_unit_tests 各源文件共用的检查宏与目录工具
#pragma once
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "settings/settings.h"
#include "suzu_core.h"

inline int g_failed = 0, g_checks = 0;
inline const char * g_case = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            g_failed++;                                                                   \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", g_case, __FILE__, __LINE__, #cond); \
        }                                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        g_checks++;                                                                                 \
        auto va_ = (a);                                                                             \
        auto vb_ = (b);                                                                             \
        if (!(va_ == vb_)) {                                                                        \
            g_failed++;                                                                             \
            std::ostringstream o_;                                                                  \
            o_ << va_ << " != " << vb_;                                                             \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s == %s (%s)\n", g_case, __FILE__, __LINE__, #a, #b, \
                         o_.str().c_str());                                                         \
        }                                                                                           \
    } while (0)

inline std::filesystem::path g_root;

inline std::filesystem::path fresh_dir(const char * name) {
    std::filesystem::path p = g_root / name;
    std::filesystem::remove_all(p);
    std::filesystem::create_directories(p);
    return p;
}

inline std::string slurp(const std::filesystem::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}

inline std::string read_settings(const std::filesystem::path & dir) {
    std::string j;
    CHECK_EQ(suzu::input::settings::read_json(dir.u8string(), &j), SUZU_OK);
    return j;
}

// 放在单独源文件里的用例
void test_shuangpin_settings();
void test_t9_settings();
