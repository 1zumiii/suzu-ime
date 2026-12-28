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
        now += 60000; one("ni", "你"); s.host_edit(HostEdit::Other); one("qu", "去");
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

struct Faces : Extension {                       // 每个候选后面跟一个 Emoji，读音沿用前一个
    Base base;
    size_t at = 0;
    bool face = false;
    void begin(Base b) override { base = std::move(b); at = 0; face = false; }
    bool next(Item & out) override {
        const Candidate * c = base(at);
        if (!c) return false;
        out = {*c, static_cast<int>(at), face};
        if (face) { out.cand.text = "😅" + c->text; at++; }
        face = !face;
        return true;
    }
};

void test_faces() {                              // 选的是 Emoji，不能当成打出了它跟着的那个词
    int64_t now = 0;
    Options o;
    o.clock = [&] { return now; };
    o.page_size = 40;
    Core core(lexicon(), pinyin(), o);
    Faces ext;
    Session s(core, &ext);
    const auto choose = [&](const char * text) {
        const auto v = s.view().view.candidates;
        const auto at = std::find(v.begin(), v.end(), text);
        CHECK(at != v.end());
        if (at == v.end()) return;
        const uint64_t id = s.select(s.view().view.page_token, static_cast<int>(at - v.begin())).commit_id;
        if (id) { core.receipt(id, true); now += 1000; }
    };
    type(s, "ni"); choose("你"); type(s, "qu"); choose("😅去"); type(s, "wo"); choose("我");   // 前后都不接
    CHECK(core.phrases().size() == 0);
    type(s, "qu"); choose("去");
    CHECK(core.phrases().size() == 1 && rec(core.phrases(), "wo qu", "我去"));
    now += 60000;
    type(s, "xiaowoqu"); choose("小"); choose("我"); choose("😅去");                            // 一口气打的，只学前面的词
    CHECK(core.words().count("小我") == 1 && core.words().count("小我去") == 0 && core.phrases().size() == 1);
}

void test_letters(const std::shared_ptr<const Spelling> & spelling) {   // 短语里夹着字母：傻子小 o
    int64_t now = 0;
    Options o;
    o.punct.half = {{',', {Punct::Commit, {"，"}}}};
    o.start_keys = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    o.clock = [&] { return now; };
    Core core(lexicon(), spelling, o);
    Session s(core);
    const auto done = [&](const Output & out) { core.receipt(out.commit_id, true); now += 1000; return out.commit; };
    const auto one = [&](const char * code, const char * text) {
        type(s, code);
        const auto v = s.view().view.candidates;
        const auto at = std::find(v.begin(), v.end(), text);
        CHECK(at != v.end());
        if (at == v.end()) { s.key(kEscape, 0); return; }
        done(s.select(s.view().view.page_token, static_cast<int>(at - v.begin())));
    };
    const auto raw = [&](const char * code) { type(s, code); done(s.key(kReturn, 0)); };
    const auto first = [&](const char * code) {
        type(s, code);
        const auto v = s.view().view.candidates;
        s.key(kEscape, 0);
        return v.empty() ? std::string() : v[0];
    };
    const auto apart = [&] { now += 60000; };

    one("nihao", "你好"); one("xiao", "小"); raw("o");
    CHECK(rec(core.phrases(), "ni hao xiao /o", "你好小o") && rec(core.phrases(), "xiao /o", "小o"));
    CHECK(core.words().count("o") == 0 && core.words().count("小o") == 0);   // 只在短语里，不进会同步的用户词
    CHECK(first("nihaoxiaoo") == "你好小o" && first("xiaoo") == "小o" && first("woxiaoo") == "我小o");
    one("nihaoxiaoo", "你好小o");
    CHECK(rec(core.phrases(), "ni hao xiao /o", "你好小o")->c == 2 && core.words().count("你好小o") == 0);

    apart(); one("xiao", "小"); raw("V"); one("hao", "好");       // 拼不成音节的字母，后面还能接着打
    CHECK(rec(core.phrases(), "xiao /v hao", "小V好") && rec(core.phrases(), "/v hao", "V好"));
    CHECK(first("xiaov") == "小V" && first("xiaoV") == "小V" && first("xiaovhao") == "小V好" && first("woxiaovhao") == "我小V好" && first("vhao") == "V好");
    CHECK(first("niv").find("V") == std::string::npos && first("haov") == "好");             // 没拼过的还是原来那样
    type(s, "xiaovhao");
    CHECK((s.view().view.cuts == std::vector<uint32_t>{4, 5, 8}));
    s.key(kEscape, 0);

    apart(); one("wo", "我"); type(s, "ok"); done(s.set_switches({true, false, false})); s.set_switches({});   // 切到英文时原样上屏
    CHECK(rec(core.phrases(), "wo /ok", "我ok"));
    one("ni", "你");
    CHECK(!rec(core.phrases(), "/ok ni", "ok你"));                  // 切过英文，中间打了什么不知道
    apart(); raw("ok"); raw("la");
    CHECK(!rec(core.phrases(), "/ok /la", "okla"));                 // 全是字母的不记
    apart(); type(s, "xiao'gg"); one("", "小"); done(s.key(kReturn, 0));   // 选了前面，后面的字母原样上屏
    CHECK(rec(core.phrases(), "xiao /gg", "小gg"));

    apart(); one("wo", "我"); raw("k"); s.key(kBackspace, 0);           // 打错了马上删
    CHECK(!rec(core.phrases(), "wo /k", "我k"));
    apart(); type(s, "ni,"); one("qu", "去");                          // 带着标点上屏的，后面不接
    CHECK(!rec(core.phrases(), "ni qu", "你去"));

    type(s, "xiaoo");                                                // 删掉的不再出现，也不会再拼回来
    CHECK(s.forget(s.view().view.page_token, 0).handled);
    s.key(kEscape, 0);
    CHECK(first("xiaoo") != "小o" && core.words().size() > 0 && !rec(core.words(), "xiao /o", "小o"));
    apart(); one("xiao", "小"); raw("o");
    CHECK(first("xiaoo") != "小o");

    core.use_phrases(false);                                         // 关掉：不出也不学，学过的留着
    const size_t kept = core.phrases().size();
    apart(); one("wo", "我"); raw("x");
    CHECK(first("xiaov") == "小" && core.phrases().size() == kept);
    core.use_phrases(true);
    CHECK(first("xiaov") == "小V");
    core.phrases().clear();
    CHECK(first("xiaov") == "小" && core.phrases().size() == 0);
}

void test_trim(const fs::path & dir) {   // 只留最近见过的，重开后一致
    const std::string path = (dir / "p.tsv").u8string();
    std::string err;
    {
        UserWords w;
        CHECK(w.open(path, &err));
        for (int i = 0; i < 110; i++) w.learn({"a", std::to_string(i)}, {});
        w.forget(WordKey{"a", "1"});
        w.trim(100);
        CHECK(w.size() == 110);                  // 多得不多，先不整理
        w.learn({"a", "0"}, {});
        w.learn({"a", "110"}, {});
        w.trim(100);
        CHECK(w.size() == 101 && w.find({"a", "0"}) && w.find({"a", "110"}) && !w.find({"a", "2"}) && w.find({"a", "1"})->c < 0);   // 删除记录留着
    }
    UserWords w;
    CHECK(w.open(path, &err) && w.size() == 101 && !w.find({"a", "2"}));
    // 删除记录攒得再多，在用的没多出一成也不整理：否则满了以后每次上屏都要重写整个文件
    for (int i = 0; i < 40; i++) w.ban({"b", std::to_string(i)});
    for (int i = 0; i < 5; i++) {
        w.learn({"c", std::to_string(i)}, {});
        const auto before = fs::file_size(path);
        w.trim(100);
        CHECK(fs::file_size(path) == before && w.size() == static_cast<size_t>(142 + i));
    }
}

}  // namespace

void test_days(const std::string & dir) {   // 每天从哪一条起：存得住、整理后还在；成批删除
    const std::string file = dir + "/days.tsv";
    std::string err;
    {
        UserWords w;
        CHECK(w.open(file, &err));
        w.learn({"a b", "甲"}, {});
        w.on(20261223); w.learn({"a c", "乙"}, {}); w.on(20261223); w.learn({"a d", "丙"}, {});
        w.on(20261224); w.learn({"a c", "乙"}, {});
        CHECK(w.day_of(w.find({"a b", "甲"})->t) == 0 && w.day_of(w.find({"a c", "乙"})->t) == 20261224 && w.day_of(w.find({"a d", "丙"})->t) == 20261223);
        CHECK(w.activity() == (std::map<int, uint64_t>{{20261223, 2}, {20261224, 1}}));
        CHECK(w.forget(std::vector<WordKey>{{"a b", "甲"}, {"a x", "无"}, {"a d", "丙"}}) == 2 && w.size() == 3 && w.activity()[20261224] == 2);
    }
    UserWords w;
    CHECK(w.open(file, &err) && w.size() == 3 && w.skipped_lines() == 0);
    CHECK(w.find({"a b", "甲"})->c < 0 && w.day_of(w.find({"a c", "乙"})->t) == 20261224);
    CHECK(w.restore({"a b", "甲"}) && w.restore({"a d", "丙"}));
    w.trim(1);                                   // 整份重写
    w.learn({"a e", "丁"}, {});
    CHECK(w.size() == 2 && w.day_of(w.find({"a e", "丁"})->t) == 20261224);
    UserWords again;
    CHECK(again.open(file, &err) && again.day_of(again.find({"a e", "丁"})->t) == 20261224 && again.activity()[20261223] == 2);   // 词清掉了，次数还在
    w.clear();
    CHECK(again.open(file, &err) && again.size() == 0 && again.day_of(1u << 20) == 0);
}

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path dir = fs::u8path(argv[1]);
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path p = dir / "t.dict.yaml";
    std::ofstream(p, std::ios::binary) << "---\nname: t\n...\n我\two\t500\n想\txiang\t300\n去\tqu\t300\n想去\txiang qu\t400\n你\tni\t400\n好\thao\t300\n你好\tni hao\t900\n小\txiao\t300\n哦\to\t300\n";
    std::string err;
    g_lex = WordIndex::build({p.u8string()}, &err);
    if (!g_lex) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    test_phrases();
    test_faces();
    test_letters(pinyin());
    std::vector<std::string> syllables;
    for (uint16_t i = 0; i < g_lex->syllable_count(); i++) syllables.push_back(g_lex->syllable(i));
    RuleSpelling::Options slips;
    slips.typo_rules = true;                     // 会把字母当成多按的键
    test_letters(std::make_shared<RuleSpelling>(syllables, std::vector<std::string>{"abbrev/^([a-z]).+$/$1/"}, slips));
    test_trim(dir);
    test_days(dir.u8string());
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
