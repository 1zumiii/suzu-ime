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
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.count("星河") == 2 && w.count("你好") == 0 && w.restore(nh) && w.count("你好") == 3); }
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

void test_merge() {            // 并入别处的词库：次数取大的，删除记号跟着次数走，重复并入不变
    const fs::path f = g_dir / "merge.tsv";
    auto get = [](const UserWords & w, const WordKey & k) {
        UserWords::Record r{};
        w.each([&](const WordKey & key, const UserWords::Record & rec) { if (key.code == k.code && key.text == k.text) r = rec; });
        return r;
    };
    const WordKey a{"ni hao", "你好"}, b{"shi jie", "世界"}, c{"tian qi", "天气"};
    const std::vector<UserWords::Entry> theirs{{a, {5, 2.0, 90}}, {b, {-3, 0.5, 80}}, {c, {1, 0.1, 100}}};
    {
        UserWords w;
        CHECK(w.open(f.u8string(), nullptr));
        w.merge(theirs, 100);                       // 空的：原样搬入
        CHECK(w.size() == 3 && w.tick() == 100 && get(w, a).c == 5 && get(w, a).d == 2.0 && get(w, a).t == 90 && get(w, b).c == -3);
        const std::string before = slurp(f);
        w.merge(theirs, 100);
        CHECK(slurp(f) == before);
        w.merge({{a, {2, 0.1, 50}}, {b, {4, 9.0, 60}}, {{"a b", "x\ty"}, {1, 1, 1}}}, 60);
        CHECK(get(w, a).c == 5 && get(w, b).c == 4 && w.size() == 3);   // 次数更大的一方说了算；写不进文件的词不收
        CHECK(w.tick() == 100);
    }
    UserWords w;
    CHECK(w.open(f.u8string(), nullptr) && w.size() == 3 && w.tick() == 100 && get(w, b).c == 4);

    // 两台设备有同样的词：删除、恢复都传得过去，谁先并谁后并结果一样
    UserWords x, y;
    auto sync = [&](bool x_first) {
        std::vector<UserWords::Entry> ex, ey;
        x.each([&](const WordKey & k, const UserWords::Record & r) { ex.push_back({k, r}); });
        y.each([&](const WordKey & k, const UserWords::Record & r) { ey.push_back({k, r}); });
        const uint64_t tx = x.tick(), ty = y.tick();
        if (x_first) { x.merge(ey, ty); y.merge(ex, tx); } else { y.merge(ex, tx); x.merge(ey, ty); }
        return get(x, a).c == get(y, a).c ? get(x, a).c : 0;
    };
    x.merge(theirs, 100);
    y.merge(theirs, 100);
    CHECK(x.forget(a) && sync(true) == -6 && y.count("你好") == 0);
    CHECK(y.restore(a) && sync(false) == 7);
    CHECK(x.forget(a));
    y.learn(a, {});                               // 一边删、一边又用了一次：删除优先
    CHECK(sync(true) == -8);
    y.learn(a, {});                               // 之后再用就回来
    CHECK(sync(false) == 9);
    UserWords old_x, old_y;                       // 旧版本留下的：次数相同，一边已删除
    old_x.merge({{a, {-5, 1, 90}}}, 100);
    old_y.merge({{a, {5, 1, 90}}}, 100);
    old_y.merge({{a, {-5, 1, 90}}}, 100);
    old_x.merge({{a, {5, 1, 90}}}, 100);
    CHECK(get(old_x, a).c == -5 && get(old_y, a).c == -5);
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    fs::create_directories(g_dir);
    test_user_file();
    test_write_failure();
    test_merge();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
