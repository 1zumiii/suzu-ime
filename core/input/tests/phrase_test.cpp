// 短语学习：连着上屏的几段拼成短语
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>

#include "input/session.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

std::shared_ptr<const WordIndex> g_lex;
std::shared_ptr<const WordIndex> lexicon() { return g_lex; }

std::shared_ptr<const Spelling> pinyin() {
    std::vector<std::string> v;
    for (uint16_t i = 0; i < g_lex->syllable_count(); i++) v.push_back(g_lex->syllable(i));
    return std::make_shared<FullPinyin>(v);
}

void type(Session & s, const std::string & keys) { for (char c : keys) s.key(static_cast<unsigned char>(c), 0); }

bool has(const Output & o, const std::string & t) {
    return std::find(o.view.candidates.begin(), o.view.candidates.end(), t) != o.view.candidates.end();
}

using Record = std::optional<UserWords::Record>;
Record rec(const UserWords & w, const char * code, const char * text) {
    const auto * r = w.find({code, text});
    return r ? Record(*r) : Record();
}

void test_phrases() {
    int64_t now = 0;
    Options o;
    o.punct.half = {{',', {Punct::Commit, {"，"}}}};
    o.clock = [&] { return now; };
    const auto run = [&](auto && steps) {
        Core core(lexicon(), pinyin(), o);
        Session s(core);
        const auto one = [&](const char * code, const char * text, bool ok = true) {
            type(s, code);
            const auto v = s.view().view.candidates;
            const auto at = std::find(v.begin(), v.end(), text);
            CHECK(at != v.end());
            if (at == v.end()) { s.key(kEscape, 0); return; }
            const uint64_t id = s.select(s.view().view.page_token, static_cast<int>(at - v.begin())).commit_id;
            core.receipt(id, ok);
            now += 1000;
        };
        steps(core, s, one);
    };
    run([&](Core & c, Session & s, auto one) {                        // 见一次就能一口气打出来，最多拼三段
        one("ni", "你"); one("qu", "去"); one("wo", "我"); one("xiang", "想");
        CHECK(rec(c.phrases(), "ni qu", "你去") && rec(c.phrases(), "ni qu wo", "你去我") && rec(c.phrases(), "qu wo xiang", "去我想"));
        CHECK(!rec(c.phrases(), "ni qu wo xiang", "你去我想"));
        CHECK(c.words().count("你去") == 0);                           // 用户词里没有，不会跟着同步
        type(s, "niquwo");
        CHECK(!s.view().view.candidates.empty() && s.view().view.candidates[0] == "你去我");
        s.key(kEscape, 0);
        one("niqu", "你去");                                           // 真的一口气打过，才成为用户词
        CHECK(c.words().count("你去") == 1);
        now += 60000; one("ni", "你"); one("qu", "去");
        CHECK(rec(c.phrases(), "ni qu", "你去")->c == 1 && c.words().count("你去") == 1);
    });
    run([&](Core & c, Session &, auto one) {                          // 词库里有的两字词算用过一次，更长的当作短语
        one("xiang", "想"); one("qu", "去");
        CHECK(c.words().count("想去") == 1 && !rec(c.phrases(), "xiang qu", "想去"));
        now += 60000; one("wo", "我"); one("xiangqu", "想去");
        CHECK(rec(c.phrases(), "wo xiang qu", "我想去") && c.words().count("我想去") == 0);
    });
    run([&](Core & c, Session & s, auto one) {                        // 隔得久、打了标点、动了光标、删了字、换了地方：都不连
        one("ni", "你"); now += 5000; one("qu", "去");
        now += 60000; one("ni", "你"); s.key(',', 0); one("qu", "去");
        now += 60000; one("ni", "你"); s.key(kLeft, 0); one("qu", "去");
        now += 60000; one("ni", "你"); s.break_run(); one("qu", "去");
        now += 60000; one("ni", "你"); s.blur(); one("qu", "去");
        now += 60000; one("ni", "你"); one("qu", "去", false);          // 没上成屏
        CHECK(c.phrases().size() == 0);
        now += 60000; one("ni", "你"); one("qu", "去"); s.key(kBackspace, 0);   // 打错了马上删
        CHECK(c.phrases().size() == 0);
        s.set_learning(false);
        now += 60000; one("ni", "你"); one("qu", "去");
        CHECK(c.phrases().size() == 0);
    });
    run([&](Core & c, Session & s, auto one) {                        // 删掉的不再出现，也不会再拼回来
        one("ni", "你"); one("qu", "去");
        for (int i = 0; i < 2; i++) {
            type(s, "niqu");
            const auto v = s.view().view.candidates;
            const auto at = std::find(v.begin(), v.end(), "你去");
            if (i == 0) CHECK(at != v.end());
            if (i == 0 && at != v.end()) s.forget(s.view().view.page_token, static_cast<int>(at - v.begin()));
            CHECK(rec(c.words(), "ni qu", "你去") && rec(c.words(), "ni qu", "你去")->c < 0);
            s.key(kEscape, 0);
            now += 60000; one("ni", "你"); one("qu", "去");
        }
        CHECK(rec(c.phrases(), "ni qu", "你去")->c == 1 && c.words().count("你去") == 0);
    });
}

void test_trim(const fs::path & dir) {   // 只留最近见过的，重开后一致
    const std::string path = (dir / "p.tsv").u8string();
    std::string err;
    {
        UserWords w;
        CHECK(w.open(path, &err));
        for (int i = 0; i < 110; i++) w.learn({"a", std::to_string(i)}, {});
        w.trim(100);
        CHECK(w.size() == 110);                  // 多得不多，先不整理
        w.learn({"a", "0"}, {});
        w.learn({"a", "110"}, {});
        w.trim(100);
        CHECK(w.size() == 100 && w.find({"a", "0"}) && w.find({"a", "110"}) && !w.find({"a", "1"}));
    }
    UserWords w;
    CHECK(w.open(path, &err) && w.size() == 100 && !w.find({"a", "1"}));
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path dir = fs::u8path(argv[1]);
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path p = dir / "t.dict.yaml";
    std::ofstream(p, std::ios::binary) << "---\nname: t\n...\n我\two\t500\n想\txiang\t300\n去\tqu\t300\n想去\txiang qu\t400\n你\tni\t400\n好\thao\t300\n你好\tni hao\t900\n";
    std::string err;
    g_lex = WordIndex::build({p.u8string()}, &err);
    if (!g_lex) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    test_phrases();
    test_trim(dir);
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
