// 用户词与拼写习惯的文件：断电、损坏、更新的版本、写不进去。只写参数给出的临时目录。
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "input/spelling_habits.h"
#include "input/user_words.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

fs::path g_dir;

std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void spill(const fs::path & p, const std::string & s) { std::ofstream(p, std::ios::binary | std::ios::trunc) << s; }

void test_user_file() {
    const fs::path p = g_dir / "用户词.tsv";
    std::string err;
    const WordKey xh{"xing he", "星河"}, nh{"ni hao", "你好"};
    {
        UserWords w;
        CHECK(w.open(p.u8string(), &err));
        w.learn(xh, {});
        w.learn(xh, {});
        w.learn(nh, {});
        CHECK(w.forget(nh) && !w.forget(nh));
        CHECK(w.count("星河") == 2 && w.count("你好") == 0);
    }
    const std::string good = slurp(p);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.count("星河") == 2 && w.count("你好") == 0 && w.restore(nh) && w.count("你好") == 1); }
    // 在任意一处断电：能打开，读到的次数不会超过已写入的
    for (size_t n = 0; n < good.size(); n++) {
        spill(p, good.substr(0, n));
        UserWords w;
        const bool ok = w.open(p.u8string(), &err);
        const bool header_cut = n > 0 && n < good.find('\n');
        CHECK(ok != header_cut);
        CHECK(w.count("星河") <= 2);
        if (ok) { w.learn(nh, {}); UserWords again; CHECK(again.open(p.u8string(), &err) && again.count("你好") >= 1 && again.skipped_lines() == 0); }
    }
    // 中间坏了一行：其余照读，原文件留底
    std::string bad = good;
    bad[good.find("星河") + 1] ^= 1;
    spill(p, bad);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 1 && w.count("星河") == 2); }
    CHECK(slurp(fs::u8path(p.u8string() + ".damaged")) == bad);
    // 更新的版本写的文件：不动它，本次只在内存里学习
    spill(p, "# suzu-user-words 9\nwhatever\n");
    { UserWords w; CHECK(!w.open(p.u8string(), &err) && !w.persistent()); w.learn(nh, {}); CHECK(w.count("你好") == 1); }
    CHECK(slurp(p) == "# suzu-user-words 9\nwhatever\n");
}

void test_write_failure() {   // 写不进去时如实报告，内容不丢，能写了就补上
    const fs::path dir = g_dir / "写不进", words = dir / "user.tsv", habits = dir / "habits.tsv";
    fs::create_directories(dir);
    const WordKey a{"ni hao", "你好"}, b{"xing he", "星河"}, c{"tian kong", "天空"};
    const auto block = [](const fs::path & p) { fs::remove(p); fs::create_directory(p); };   // 同名目录占住位置：追加与替换都会失败
    {
        UserWords w;
        CHECK(w.open(words.u8string(), nullptr) && w.saved());
        w.learn(a, {});
        CHECK(w.saved());
        block(words);
        w.learn(b, {});
        CHECK(!w.saved() && !w.save() && w.persistent() && w.count("星河") == 1);
        CHECK(!fs::exists(fs::u8path(words.u8string() + ".new")));
        fs::remove(words);
        w.learn(c, {});
        CHECK(w.saved());
        UserWords again;
        CHECK(again.open(words.u8string(), nullptr) && again.size() == 3 && again.skipped_lines() == 0);
        block(words);
        w.learn(c, {});
        fs::remove(words);
    }                                                          // 退出前再试一次
    { UserWords w; CHECK(w.open(words.u8string(), nullptr) && w.size() == 3 && w.count("天空") == 2); }
    {
        UserWords w;                                           // 用着的时候文件被删掉：不能留下一个没有文件头的
        CHECK(w.open(words.u8string(), nullptr));
        fs::remove(words);
        w.learn(a, {});
        UserWords again;
        CHECK(again.open(words.u8string(), nullptr) && again.size() == 3);
    }
    const Typed t{{"xing"}, {}};
    {
        SpellingHabits h;
        CHECK(h.open(habits.u8string()));
        block(habits);
        h.learn(t, ~0u);
        CHECK(!h.saved());
        fs::remove(habits);
        h.learn(t, ~0u);
        CHECK(h.saved() && slurp(habits).find('\t') != std::string::npos);
    }
    spill(habits, "# suzu-spelling-habits 9\nwhatever\n");   // 更新的版本写的：不动它
    { SpellingHabits h; CHECK(!h.open(habits.u8string())); h.learn(t, ~0u); }
    CHECK(slurp(habits) == "# suzu-spelling-habits 9\nwhatever\n");
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    fs::create_directories(g_dir);
    test_user_file();
    test_write_failure();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
