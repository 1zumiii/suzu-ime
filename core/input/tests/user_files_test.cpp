// 用户词与拼写习惯的文件：断电、损坏、更新的版本、写不进去。只写参数给出的临时目录。
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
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
        CHECK(w.open(p.u8string(), &err) && w.saved());
        CHECK(w.count("星河") <= 2);
        { w.learn(nh, {}); UserWords again; CHECK(again.open(p.u8string(), &err) && again.count("你好") >= 1 && again.skipped_lines() == 0); }
    }
    // 中间坏了一行：其余照读，原文件留底
    std::string bad = good;
    bad[good.find("星河") + 1] ^= 1;
    spill(p, bad);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 1 && w.count("星河") == 2); }
    CHECK(slurp(fs::u8path(p.u8string() + ".damaged")) == bad);
    // 首行坏了：后面的照读，原文件留底
    bad = good;
    bad[3] = 'X';
    spill(p, bad);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 1 && w.count("星河") == 2 && w.saved()); }
    CHECK(slurp(fs::u8path(p.u8string() + ".damaged")) == bad);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 0 && w.count("星河") == 2); }
    // 换行被别的工具改成 CRLF：不算损坏，写回原样
    std::string crlf;
    for (char c : good) { if (c == '\n') crlf += '\r'; crlf += c; }
    spill(p, crlf);
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 0 && w.count("星河") == 2); }
    CHECK(slurp(p).find('\r') == std::string::npos);
    spill(p, std::string(4096, '\0'));           // 断电后整份清零
    { UserWords w; CHECK(w.open(p.u8string(), &err) && w.skipped_lines() == 1 && w.size() == 0 && w.saved()); }
    // 更新的版本写的文件：不动它，本次只在内存里学习
    spill(p, "# suzu-user-words 9\nwhatever\n");
    { UserWords w; CHECK(!w.open(p.u8string(), &err) && !w.persistent()); w.learn(nh, {}); CHECK(!w.saved()); CHECK(w.count("你好") == 1); }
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
    {
        // 打开时要整理却写不成：照常读写，如实报告，能写了就补上
        const std::string half = slurp(words) + "half";
        spill(words, half);
        const fs::path next = fs::u8path(words.u8string() + ".new");
        fs::create_directories(next / "x");
        UserWords w;
        CHECK(w.open(words.u8string(), nullptr) && w.persistent() && !w.saved() && w.size() == 3);
        w.learn({"xin ci", "新词"}, {});
        CHECK(!w.saved() && slurp(words) == half);
        fs::remove_all(next);
        w.learn({"xin ci", "新词"}, {});
        CHECK(w.saved());
        UserWords again;
        CHECK(again.open(words.u8string(), nullptr) && again.size() == 4 && again.count("新词") == 2);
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

    // 对方多打了很多字：本机独有的词和两边都没再用的词，热度都不变
    auto heat = [&](const UserWords & u, const WordKey & k) {
        const auto r = get(u, k);
        return r.d * std::exp(-static_cast<double>(u.tick() - r.t) / 200);
    };
    auto entries = [](const UserWords & u) {
        std::vector<UserWords::Entry> v;
        u.each([&](const WordKey & k, const UserWords::Record & r) { v.push_back({k, r}); });
        return v;
    };
    UserWords p, q;
    p.merge(theirs, 100);
    q.merge(theirs, 100);
    const WordKey own{"ben ji", "本机"};
    p.learn(own, {});
    for (int i = 0; i < 1000; i++) q.learn({"dui fang", "对方" + std::to_string(i)}, {});
    const double own_before = heat(p, own), a_before = heat(p, a), a_theirs = heat(q, a);
    p.merge(entries(q), q.tick());
    CHECK(p.tick() == q.tick() && std::abs(heat(p, own) - own_before) < 1e-9 && std::abs(heat(p, a) - a_before) < 1e-9);
    q.merge(entries(p), p.tick());
    CHECK(std::abs(heat(q, a) - a_theirs) < 1e-9 && std::abs(heat(q, own) - own_before) < 1e-9);
    q.learn(a, {});                               // 真的又用过：次数传过去，热度各留各的，只会因此变热
    p.merge(entries(q), q.tick());
    q.merge(entries(p), p.tick());
    CHECK(get(p, a).c == 6 && get(q, a).c == 6 && heat(p, a) > a_before - 0.02 && std::abs(heat(q, a) - a_theirs - 1) < 1e-3);

    // 两边都用过、一边多用一次，之后那边打了很多别的字：冷下来的词不因为另一边打字少又热回来，同步几次都一样
    UserWords m, n;
    for (UserWords * u : {&m, &n}) u->learn(a, {});
    m.learn(a, {});
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 2000; i++) m.learn({"bie de", "别的" + std::to_string(i)}, {});
        const uint64_t tm = m.tick(), tn = n.tick();
        const auto em = entries(m), en = entries(n);
        m.merge(en, tn);
        n.merge(em, tm);
        CHECK(heat(m, a) < 1e-3 && get(m, a).c == 2 && get(n, a).c == 2);
    }
    n.learn(a, {});                               // 另一边真的又用了，就热回来
    m.merge(entries(n), n.tick());
    CHECK(heat(m, a) > 0.9 && get(m, a).c == 3);
}

void test_merge_three() {       // 三台设备离线各自学习、删除、恢复，两两同步几轮后一致
    std::mt19937 rnd(7);
    std::array<UserWords, 3> w;
    auto word = [&] { const int i = static_cast<int>(rnd() % 60); return WordKey{"ci", "词" + std::to_string(i)}; };
    auto sync = [&](size_t i, size_t j) {
        std::vector<UserWords::Entry> x, y;
        w[i].each([&](const WordKey & k, const UserWords::Record & r) { x.push_back({k, r}); });
        w[j].each([&](const WordKey & k, const UserWords::Record & r) { y.push_back({k, r}); });
        const uint64_t tx = w[i].tick(), ty = w[j].tick();
        w[i].merge(y, ty);
        w[j].merge(x, tx);
    };
    auto counts = [](const UserWords & u) {
        std::map<std::string, int> m;
        u.each([&](const WordKey & k, const UserWords::Record & r) { m[k.text] = r.c; });
        return m;
    };
    for (int round = 0; round < 200; round++) {
        for (auto & u : w) for (unsigned n = rnd() % 30; n > 0; n--) {
            const WordKey k = word();
            const unsigned what = rnd() % 10;
            if (what == 0) u.forget(k); else if (what == 1) u.restore(k); else u.learn(k, {});
        }
        const size_t i = rnd() % 3;
        sync(i, (i + 1) % 3);                     // 平时只同步其中一对，靠它转发
        if (round % 10 != 9) continue;
        for (int n = 0; n < 2; n++) { sync(0, 1); sync(1, 2); sync(0, 2); }
        CHECK(counts(w[0]) == counts(w[1]) && counts(w[1]) == counts(w[2]));
    }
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
    test_merge_three();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
