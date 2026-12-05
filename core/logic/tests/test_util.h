#pragma once
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace t {
namespace fs = std::filesystem;
inline int g_failed = 0, g_checks = 0;
inline const char * g_case = "";
inline fs::path g_root;

struct Case { const char * name; std::function<void()> fn; };
inline std::vector<Case> & cases() { static std::vector<Case> c; return c; }
struct Reg { Reg(const char * n, std::function<void()> f) { cases().push_back({n, std::move(f)}); } };

inline void init_root(const char * p) { g_root = p; fs::remove_all(g_root); fs::create_directories(g_root); }
inline fs::path fresh_dir(const std::string & name) {
    fs::path p = g_root / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}
inline std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}
inline void spit(const fs::path & p, const std::string & s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
}
}  // namespace t

#define TCASE_CAT2(a, b) a##b
#define TCASE_CAT(a, b) TCASE_CAT2(a, b)
#define TCASE(name) \
    static void TCASE_CAT(tc_, __LINE__)(); \
    static t::Reg TCASE_CAT(reg_, __LINE__)(name, TCASE_CAT(tc_, __LINE__)); \
    static void TCASE_CAT(tc_, __LINE__)()

#define CHECK(cond)                                                                           \
    do {                                                                                      \
        t::g_checks++;                                                                        \
        if (!(cond)) {                                                                        \
            t::g_failed++;                                                                    \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", t::g_case, __FILE__, __LINE__, #cond); \
        }                                                                                     \
    } while (0)

#define CHECK_EQ(a, b)                                                                                   \
    do {                                                                                                 \
        t::g_checks++;                                                                                   \
        auto va_ = (a);                                                                                  \
        auto vb_ = (b);                                                                                  \
        if (!(va_ == vb_)) {                                                                             \
            t::g_failed++;                                                                               \
            std::ostringstream o_;                                                                       \
            o_ << va_ << " != " << vb_;                                                                  \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s == %s (%s)\n", t::g_case, __FILE__, __LINE__, #a, #b, \
                         o_.str().c_str());                                                              \
        }                                                                                                \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) < (eps))
