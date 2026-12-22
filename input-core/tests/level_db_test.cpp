// 只读的 LevelDB 读取（hollow/level_db）。样本是真正的 LevelDB 写出的：表用 Snappy 压缩，日志里有覆盖、删除和批量写。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>

#include "hollow/level_db.h"

namespace fs = std::filesystem;
using suzu::input::hollow::read_level_db;
using suzu::input::hollow::unsnap;

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond); g_failures++; } \
    } while (0)

std::string read_file(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 3) return 2;
    const fs::path sample = fs::u8path(argv[1]), root = fs::u8path(argv[2]);
    std::error_code ec;
    fs::remove_all(root, ec);
    // 每次在副本上改坏一处
    auto broken = [&](const std::function<void(const fs::path &)> & change) {
        fs::remove_all(root, ec);
        fs::create_directories(root);
        for (const auto & e : fs::directory_iterator(sample)) fs::copy_file(e.path(), root / e.path().filename());
        change(root);
        return read_level_db(root.u8string());
    };
    auto named = [](const fs::path & dir, const char * ext) {
        for (const auto & e : fs::directory_iterator(dir)) if (e.path().extension() == ext) return e.path();
        return fs::path();
    };

    const auto db = broken([](const fs::path &) {});
    CHECK(db && !db->damaged);
    if (db) {
        const auto & r = db->rows;
        CHECK(r.size() == 59);                                     // 60 条，删 3 条，加 2 条
        CHECK(r.count("k100") && r.at("k100") == "v0" && r.at("k159") == "v59");
        CHECK(r.at("k105") == "new" && r.at("k120") == "log");     // 表里覆盖的，日志里覆盖的
        CHECK(!r.count("k110") && !r.count("k130") && !r.count("k140"));
        CHECK(r.at("z1").empty() && r.at("z2") == std::string("a\0b", 3));
        CHECK(read_file(root / "CURRENT") == read_file(sample / "CURRENT"));
        CHECK(std::distance(fs::directory_iterator(root), fs::directory_iterator()) == std::distance(fs::directory_iterator(sample), fs::directory_iterator()));
    }

    // 清单丢了：看全部文件，仍以最新的为准
    const auto lost = broken([](const fs::path & d) { fs::remove(d / "CURRENT"); });
    CHECK(lost && lost->damaged && db && lost->rows == db->rows);
    // 表坏了：只剩日志里的
    const auto flipped = broken([&](const fs::path & d) {
        const fs::path t = named(d, ".ldb");
        std::string s = read_file(t);
        s[10] = static_cast<char>(s[10] ^ 1);
        std::ofstream(t, std::ios::binary) << s;
    });
    CHECK(flipped && flipped->damaged && flipped->rows.size() == 3 && flipped->rows.count("k120"));
    // 日志末尾没写完：前面的照读，不算损坏
    const auto cut = broken([&](const fs::path & d) {
        const fs::path l = named(d, ".log");
        const std::string s = read_file(l);
        std::ofstream(l, std::ios::binary) << s.substr(0, s.size() - 5);
    });
    CHECK(cut && !cut->damaged && cut->rows.at("k120") == "log" && !cut->rows.count("z1"));
    // 日志在、但打不开（正被别的程序占用）：读得出的照给，并说明还能再试
    const auto busy = broken([&](const fs::path & d) { fs::permissions(named(d, ".log"), fs::perms::none); });
    if (!std::ifstream(named(root, ".log"))) CHECK(busy && busy->damaged && busy->unreadable);
    CHECK(db && !db->unreadable && lost && !lost->unreadable && flipped && !flipped->unreadable);
    fs::permissions(named(root, ".log"), fs::perms::owner_all);
    CHECK(!broken([](const fs::path & d) { for (const auto & e : fs::directory_iterator(d)) fs::remove(e.path()); }));
    CHECK(!read_level_db((root / "没有").u8string()));

    // Snappy：原文、近处重复（重叠复制）、各种坏数据
    CHECK(unsnap(std::string("\x05\x10" "hello", 7)) == std::string("hello"));
    CHECK(unsnap(std::string("\x0a\x04" "ab\x11\x02", 6)) == std::string("ababababab"));
    CHECK(unsnap(std::string("\x08\x04" "ab\x16\x02\x00", 7)) == std::string("abababab"));
    CHECK(!unsnap(std::string("\x0a\x04" "ab\x11\x03", 6)));       // 往前指过了头
    CHECK(!unsnap(std::string("\x05\x10" "hel", 5)));
    CHECK(!unsnap(std::string("\xff\xff\xff\xff\xff\xff", 6)));

    if (!g_failures) fs::remove_all(root, ec);
    std::printf("%s\n", g_failures ? "失败" : "通过");
    return g_failures ? 1 : 0;
}
