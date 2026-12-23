// 预编译的数据：词典索引与文字表的查找、去重与排序、缓存失效、只读目录、损坏的文件。只写参数给出的临时目录。
#include "input/text_table.h"
#include "input/word_index.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

namespace fs = std::filesystem;
using suzu::input::TextTable;
using suzu::input::WordIndex;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

void put(const fs::path & p, const std::string & s) { std::ofstream(p, std::ios::binary) << s; }
std::string get(const fs::path & p) { std::ifstream in(p, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }

const std::string kDict =
    "---\nname: 头里的行不算\n甲\tjia\t1\n...\n# 注释\n"
    "国\tguo\t900\r\n中\tzhong\t500\n种\tzhong\t700\n重\tzhong\t700\n中\tzhong\t100\n中国\tzhong guo\t900\n种果\tzhong guo\t5\n"
    "中国人民大学\tzhong guo ren min da xue\t30\n中国人民\tzhong guo ren min\t40\n众国\tzhong guo\t\n"
    "没有读音\n字数不符\tzi shu\t9\n大写\tDa xie\t9\n空\t\t9\n双  空\tshuang  kong\t9\n";

std::string all(const WordIndex & x, const std::vector<std::string> & code) {   // 恰好这个读音的词
    auto r = x.all_codes();
    for (const auto & s : code) {
        const int id = x.syllable_id(s);
        if (id < 0) return "?";
        r = x.descend(r, static_cast<uint16_t>(id));
    }
    std::string out;
    const auto w = x.words(r);
    for (uint32_t i = 0; i < w.count; i++) out += x.word_text(w.begin + i) + std::to_string(x.word_freq(w.begin + i)) + " ";
    return out;
}

void check_content(const WordIndex & x) {
    CHECK(all(x, {"zhong"}) == "种700 重700 中500 ");              // 词频降序，相同的按读入顺序，重复的留最高
    CHECK(all(x, {"zhong", "guo"}) == "中国900 种果5 众国0 ");
    CHECK(all(x, {"zhong", "guo", "ren"}) == "");                  // 有词以此开头，但没有这个词
    CHECK(all(x, {"zhong", "guo", "ren", "min"}) == "中国人民40 ");
    CHECK(all(x, {"zhong", "guo", "ren", "min", "da", "xue"}) == "中国人民大学30 ");
    CHECK(all(x, {"guo", "guo"}) == "" && all(x, {"jia"}) == "?");
    CHECK(x.word_count() == 9 && x.code_count() == 5);
    int n = 0;
    x.each_word(x.descend(x.descend(x.all_codes(), static_cast<uint16_t>(x.syllable_id("zhong"))), static_cast<uint16_t>(x.syllable_id("guo"))),
                [&](const std::vector<uint16_t> & syls, uint32_t w) { n++; CHECK(syls.size() * 3 == x.word_text(w).size()); });
    CHECK(n == 5);
}

size_t bins(const fs::path & dir) {
    size_t n = 0;
    for (const auto & e : fs::directory_iterator(dir)) {
        n += e.path().extension() == ".bin";
        CHECK(e.path().extension() != ".tmp");
    }
    return n;
}

// 随便走一遍，只要求不越界、不死循环（配合地址检查运行）
void wander(const WordIndex & x, std::mt19937 & rng) {
    for (int k = 0; k < 40; k++) {
        auto r = x.all_codes();
        for (int d = 0; d < 7 && !r.empty(); d++) {
            r = x.descend(r, static_cast<uint16_t>(rng() % (x.syllable_count() + 1)));
            const auto w = x.words(r);
            for (uint32_t i = 0; i < w.count && i < 20; i++) { x.word_text(w.begin + i); x.word_freq(w.begin + i); }
            int n = 0;
            x.each_word(r, [&](const std::vector<uint16_t> & s, uint32_t) { n++; for (uint16_t id : s) x.syllable(id); });
        }
    }
}

std::string values(const TextTable & t, TextTable::Range r) {
    std::string s;
    for (uint32_t i = r.begin; i < r.end; i++) s += std::string(t.key(i)) + "=" + std::string(t.value(i)) + " ";
    return s;
}

void check_table(const fs::path & dir, std::mt19937 & rng) {
    TextTable::Builder b;
    b.add("women", "women", 1);
    b.add("women", "Women", 5);
    b.add("women", "women", 3);
    b.add("wo", "wo");
    b.add("womens", "women's");
    b.add("x", "X");
    b.add("", "空");
    b.add("空", "");
    const auto t = b.build();
    CHECK(t && t->all().end == 5);
    if (!t) return;
    CHECK(values(*t, t->equal("women")) == "women=Women women=women ");
    CHECK(values(*t, t->prefix("wo")) == "wo=wo women=Women women=women womens=women's ");
    CHECK(t->equal("wom").empty() && t->equal("womenx").empty() && t->prefix("y").empty() && t->prefix("a").empty());
    CHECK(values(*t, t->narrow(t->prefix("wo"), 2, "men")) == values(*t, t->prefix("women")));
    CHECK(t->weight(t->equal("women").begin) == 5);
    const std::string path = (dir / "table.bin").u8string();
    CHECK(t->write(path));
    CHECK(!WordIndex::open(path, nullptr));                                    // 不会把一种文件当成另一种
    const auto m = TextTable::open(path);
    CHECK(m && m->mapped() && values(*m, m->all()) == values(*t, t->all()));
    const std::string good = get(path);
    for (int k = 0; k < 300; k++) {
        std::string s = good;
        for (int i = 0; i < 4; i++) s[120 + rng() % (s.size() - 120)] = static_cast<char>(rng());
        put(dir / "bad-table.bin", s);
        if (auto y = TextTable::open((dir / "bad-table.bin").u8string())) for (const char * q : {"w", "wo", "women", "x"}) { values(*y, y->prefix(q)); values(*y, y->equal(q)); }
    }
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path dir = fs::u8path(argv[1]), cache = dir / "缓存";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path dict = dir / "词典.dict.yaml";
    const std::vector<std::string> files{(dir / "不存在.yaml").u8string(), dict.u8string()};
    std::string err;
    CHECK(!WordIndex::load(files, cache.u8string(), &err) && !err.empty());
    put(dict, kDict);

    auto x = WordIndex::build(files, &err);
    CHECK(x && !x->mapped());
    if (!x) return 1;
    check_content(*x);
    auto a = WordIndex::load(files, cache.u8string(), &err);
    CHECK(a && a->mapped() && bins(cache) == 1);
    check_content(*a);
    fs::path file;
    for (const auto & e : fs::directory_iterator(cache)) file = e.path();
    const auto stamp = fs::last_write_time(file);
    CHECK(WordIndex::load(files, cache.u8string(), &err)->mapped() && fs::last_write_time(file) == stamp);   // 第二次直接用

    put(dict, kDict + "忠\tzhong\t9999\n");                                   // 词典变了：换新文件、删旧文件，已映射的照用
    auto b = WordIndex::load(files, cache.u8string(), &err);
    CHECK(b && all(*b, {"zhong"}) == "忠9999 种700 重700 中500 " && bins(cache) == 1);
    check_content(*a);
    for (const auto & e : fs::directory_iterator(cache)) file = e.path();

    b->write(file.u8string());                                                // 别的进程正映射着同名文件：能不能覆盖由系统决定，不能弄坏它，也不留临时文件
    CHECK(all(*b, {"zhong"}) == "忠9999 种700 重700 中500 " && bins(cache) == 1);
    {   // 编译期间别的进程先写好了同一份并映射着：用它的，不各留一份在内存里
        std::shared_ptr<const WordIndex> first;
        const auto open = [](const std::string & p) { return WordIndex::open(p, nullptr); };
        const suzu::input::CacheName name{(dir / "抢写").u8string(), "t-", "t-1.bin"};
        const auto mine = suzu::input::load_cached<WordIndex>(name, open, [&] {
            suzu::input::make_cache_dir(name);
            CHECK(b->write(name.path()));
            first = open(name.path());
            return WordIndex::build(files, nullptr);
        });
        CHECK(first && mine && mine->mapped() && all(*mine, {"zhong"}) == all(*b, {"zhong"}));
    }
    b.reset();                                                                // 映射着的文件在 Windows 上不能截断

    const std::string good = get(file);
    const auto other = WordIndex::load({dict.u8string()}, cache.u8string(), &err);   // 另一组词典互不影响
    CHECK(other && bins(cache) == 2);
    for (size_t n : {size_t{0}, size_t{7}, size_t{100}, good.size() / 2, good.size() - 1}) {       // 截断：重新编译
        put(file, good.substr(0, n));
        CHECK(!WordIndex::open(file.u8string(), &err));
        auto c = WordIndex::load(files, cache.u8string(), &err);
        CHECK(c && c->mapped() && get(file) == good);
    }
    {   // 只留用到的，别的文件不动
        std::vector<std::string> used;
        {
            const suzu::input::CacheUse use(&used);
            WordIndex::load(files, cache.u8string(), &err);
        }
        WordIndex::load({dict.u8string()}, cache.u8string(), &err);
        put(cache / "generation", "1");
        CHECK(used.size() == 1 && used[0] == file.filename().u8string());
        suzu::input::drop_unused(cache.u8string(), used);
        CHECK(fs::exists(file) && fs::exists(cache / "generation") && bins(cache) == 1);
        fs::remove(cache / "generation");
    }
    put(dir / "占位", "");
    auto c = WordIndex::load(files, (dir / "占位").u8string(), &err);          // 写不了缓存：用内存里的
    CHECK(c && !c->mapped() && all(*c, {"zhong"}) == "忠9999 种700 重700 中500 ");

    std::mt19937 rng(7);
    const fs::path bad = dir / "bad.bin";
    int opened = 0;
    for (int k = 0; k < 400; k++) {
        std::string s = good;
        for (int i = 0; i < 6; i++) s[216 + rng() % (s.size() - 216)] = static_cast<char>(rng());
        put(bad, s);
        if (auto y = WordIndex::open(bad.u8string(), &err)) { opened++; wander(*y, rng); }
    }
    CHECK(opened > 0);
    check_table(dir, rng);
    std::printf("%d 项失败（损坏后仍能打开 %d 份）\n", g_failed, opened);
    return g_failed ? 1 : 0;
}
