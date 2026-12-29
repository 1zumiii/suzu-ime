// 契约场景覆盖不到的部分：评分器的影响与故障、一段原码对应多个音节、随机按键。
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>

#include "input/grammar.h"
#include "input/session.h"
#include "logic/shuangpin_schemes.h"
#include "logic/spelling_rules.h"

namespace fs = std::filesystem;
using namespace suzu;
using namespace suzu::input;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

fs::path g_dir;

std::shared_ptr<const WordIndex> lexicon() {
    static const auto lex = [] {
        const fs::path p = g_dir / "t.dict.yaml";
        std::ofstream out(p, std::ios::binary);
        out << "---\nname: t\n...\n"
               "我\two\t500\n想\txiang\t300\n去\tqu\t300\n想去\txiang qu\t400\n向\txiang\t200\n区\tqu\t100\n你\tni\t400\n好\thao\t300\n"
               "你好\tni hao\t900\n西\txi\t300\n安\tan\t300\n先\txian\t400\n西安\txi an\t500\n女\tnv\t300\n虐\tnve\t100\n"
               "去我\tqu wo\t1\n生僻\tsheng pi\n你好我想去西安\tni hao wo xiang qu xi an\t10\n";
        for (int i = 0; i < 60; i++) {   // 60 个同音字
            const int u = 0x5000 + i;
            out << static_cast<char>(0xE0 | u >> 12) << static_cast<char>(0x80 | (u >> 6 & 63)) << static_cast<char>(0x80 | (u & 63))
                << "\tyi\t" << 100 - i << '\n';
        }
        out.close();
        std::string err;
        auto l = WordIndex::load({p.u8string()}, (g_dir / "cache").u8string(), &err);
        if (!l || !l->mapped()) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
        return l;
    }();
    return lex;
}

uint16_t syl(const std::string & s) {
    for (uint16_t i = 0; i < lexicon()->syllable_count(); i++) if (lexicon()->syllable(i) == s) return i;
    std::exit(2);
}

std::shared_ptr<const Spelling> pinyin() {
    std::vector<std::string> v;
    for (uint16_t i = 0; i < lexicon()->syllable_count(); i++) v.push_back(lexicon()->syllable(i));
    return std::make_shared<FullPinyin>(v);
}

Output type(Session & s, const std::string & keys) {
    Output o = s.view();
    for (char c : keys) o = s.key(static_cast<unsigned char>(c), 0);
    return o;
}

bool has(const Output & o, const std::string & t) {
    return std::find(o.view.candidates.begin(), o.view.candidates.end(), t) != o.view.candidates.end();
}

struct FakeScorer final : PathScorer {
    std::string favour;        // 偏爱的词
    int fail_after = -1;       // 第几次调用起失败
    int hist = 0, calls = 0;
    size_t most_words = 0;
    int history() const override { return hist; }
    bool score(std::string_view, const std::vector<Request> & reqs, float * out) override {
        if (fail_after >= 0 && calls++ >= fail_after) return false;
        for (size_t i = 0; i < reqs.size(); i++) {
            size_t n = 1;
            for (const PathNode * p = reqs[i].prev; p && p->group; p = p->prev) n++;
            most_words = std::max(most_words, n);
            out[i] = reqs[i].text == favour ? 50.f : 0.f;
        }
        return true;
    }
};

void test_scorer() {
    Options all;
    all.search.sentences = all.page_size = 9;
    Core core(lexicon(), pinyin(), all);
    Session s(core);
    CHECK(type(s, "woxiangqu").view.candidates[0] == "我想去");
    s.key(kEscape, 0);
    auto f = std::make_shared<FakeScorer>();
    f->favour = "向";
    for (int hist : {0, 1, -1}) {
        f->hist = hist;
        core.set_scorer(f);
        const Output o = type(s, "woxiangqu");
        CHECK(o.view.candidates[0].rfind("我向", 0) == 0);      // 改变了搜索结果
        CHECK(o.commit_id == 0);                               // 但不会上屏
        CHECK(has(o, "我想去"));                                // 基础路径还在
        s.key(kEscape, 0);
    }
    CHECK(f->most_words == 3);
    for (int n = 0; n < 5; n++) {                              // 任何时候失败，都回到无评分器的结果
        f->fail_after = n;
        type(s, "woxiangq");
        f->calls = 0;                                          // 只数最后一键的查询，它分三次评分
        const std::string top = type(s, "u").view.candidates[0];
        CHECK(top == (n < 3 ? "我想去" : "我向去"));
        s.key(kEscape, 0);
    }
    Options opt;
    opt.deadline = [] { return [] { return true; }; };         // 一开始就超时
    f->fail_after = -1;
    Core late(lexicon(), pinyin(), opt);
    late.set_scorer(f);
    Session t(late);
    CHECK(type(t, "woxiangqu").view.candidates[0] == "我想去");
}

// 一段原码对应多个音节（九键就是这样）：搜索层不用改
struct Keypad final : Spelling {
    SyllableGraph parse(const std::string & raw, uint32_t from, const PairCosts &, std::vector<Latin>) const override {
        SyllableGraph g;
        g.start = from;
        g.reach = static_cast<uint32_t>(raw.size());
        g.out.resize(raw.size() + 1);
        for (uint32_t p = from; p + 2 <= raw.size(); p += 2) g.out[p].push_back({p + 2, {syl("wo"), syl("ni"), syl("qu")}, Match::Exact, 0.f});
        return g;
    }
    bool is_key(char c) const override { return c >= '0' && c <= '9'; }
};

void test_ambiguous_code() {
    Core core(lexicon(), std::make_shared<Keypad>());
    Session s(core);
    const Output o = type(s, "xx");
    CHECK(has(o, "我") && has(o, "你") && has(o, "去"));
    type(s, "xx");
    CHECK(s.view().view.candidates[0] == "去我");              // 两段各自歧义，合起来查到词
}

void test_spelling() {
    Core core(lexicon(), pinyin());
    Session s(core);
    auto first = [&](const std::string & k) { s.key(kEscape, 0); return type(s, k); };
    CHECK(has(first("xian"), "先"));
    CHECK(has(first("xian"), "西安"));
    CHECK(first("xian").view.candidates[0] == "西安" || first("xian").view.candidates[0] == "先");
    CHECK(!has(first("xi'an"), "先"));
    CHECK(has(first("nue"), "虐") && has(first("nve"), "虐") && has(first("qv"), "去"));
    CHECK(first("woxiangq").view.candidates[0] == "我想去");    // 末尾没打完
    CHECK(first("nihaowoxiangquxian").view.candidates[0] == "你好我想去西安");
    const Output junk = first("woiii");                         // 后半段认不出来，前半段照样能选
    CHECK(has(junk, "我"));
    CHECK(s.select(junk.view.page_token, 0).view.rest == "iii");
    CHECK(s.key(kReturn, 0).commit == "我iii");
    CHECK(first("iii").view.candidates.empty());
    CHECK(s.key(kSpace, 0).commit == "iii");
    const Output comma = (type(s, "nihao"), s.key(',', 0));
    CHECK(comma.handled && comma.commit == "你好,");
}

// 拼写规则表：模糊音、误触、简拼、没打完、长词
std::shared_ptr<const WordIndex> wide_lexicon() {
    static const auto lex = [] {
        const fs::path p = g_dir / "w.dict.yaml";
        std::ofstream(p, std::ios::binary) <<
            "---\nname: w\n...\n"
            "中\tzhong\t900\n宗\tzong\t100\n国\tguo\t900\n人\tren\t900\n民\tmin\t500\n共\tgong\t500\n和\the\t900\n华\thua\t500\n"
            "点\tdian\t500\n个\tge\t900\n赞\tzan\t300\n电\tdian\t400\n子\tzi\t800\n大\tda\t900\n学\txue\t600\n许\txu\t400\n"
            "边\tbian\t500\n币\tbi\t300\n啊\ta\t800\n安\tan\t400\n全\tquan\t400\n更\tgeng\t600\n女\tnv\t400\n星\txing\t500\n"
            "中国\tzhong guo\t900\n点个赞\tdian ge zan\t300\n电子\tdian zi\t400\n大学\tda xue\t800\n更安全\tgeng an quan\t200\n"
            "中华人民\tzhong hua ren min\t300\n中华人民共和国\tzhong hua ren min gong he guo\t500\n"
            "中国人民大学中国人民大学\tzhong guo ren min da xue zhong guo ren min da xue\t5\n";
        std::string err;
        auto l = WordIndex::load({p.u8string()}, (g_dir / "cache").u8string(), &err);
        if (!l || !l->mapped()) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
        return l;
    }();
    return lex;
}

std::vector<std::string> names(const WordIndex & l) {
    std::vector<std::string> v;
    for (uint16_t i = 0; i < l.syllable_count(); i++) v.push_back(l.syllable(i));
    return v;
}

const std::vector<std::string> kRules = {"erase/^hm$/", "derive/^zhong$/zhogn/", "abbrev/^([a-z]).+$/$1/", "abbrev/^([zcs]h).+$/$1/",
                                         "derive/^([jqxy])u/$1v/", "derive/^([zcs])h/$1/", "derive/ang$/an/", "这不是规则"};

// 个人拼写习惯：常打错的一对会排到前面，偶尔一次不会；撤回、重启与坏文件
void test_habits() {
    const fs::path file = g_dir / "habits.txt";
    fs::remove(file);
    RuleSpelling::Options so;
    Options opt;
    opt.page_size = 9;
    Core core(wide_lexicon(), std::make_shared<RuleSpelling>(names(*wide_lexicon()), kRules, so), opt);
    core.habits().open(file.u8string());
    const size_t zh = static_cast<size_t>(suzu::logic::spelling::Pair::Zh_Z), n = static_cast<size_t>(suzu::logic::spelling::Pair::N_L);
    const float before = core.habits().costs()[zh];
    Session s(core);
    auto page = [&](const std::string & k) { s.key(kEscape, 0); return type(s, k); };
    auto choose = [&](const std::string & k, const std::string & text) {
        const Output o = page(k);
        const auto & c = o.view.candidates;
        const auto it = std::find(c.begin(), c.end(), text);
        CHECK(it != c.end());
        return s.select(o.view.page_token, static_cast<int>(it - c.begin()));
    };
    Output o = choose("zongguo", "中国");
    CHECK(core.habits().costs()[zh] == before);                              // 没有回执不学习
    core.receipt(o.commit_id, false);
    CHECK(core.habits().costs()[zh] == before);
    core.receipt(choose("zhongguo", "中国").commit_id, true);
    CHECK(core.habits().costs()[zh] < before);                               // 打对一次，略微更不像会错
    const float right = core.habits().costs()[zh];
    o = choose("zongguo", "中国");
    core.receipt(o.commit_id, true);
    CHECK(core.habits().costs()[zh] > right);
    s.key(kBackspace, 0);                                                    // 上屏后马上退格：撤回
    CHECK(std::abs(core.habits().costs()[zh] - right) < 1e-4f);
    core.receipt(choose("zg", "中国").commit_id, true);                       // 简拼看不出对错
    CHECK(std::abs(core.habits().costs()[zh] - right) < 1e-4f);
    CHECK(page("zong").view.candidates.at(0) == "宗");
    for (int i = 0; i < 40; i++) core.habits().learn({{"zhong"}, {static_cast<uint8_t>(zh)}}, 1u << zh);
    CHECK(core.habits().costs()[zh] > -1.5f && page("zong").view.candidates.at(0) == "中");
    core.habits().learn({{"ni"}, {}}, 1u << zh);                              // 方案里没开的不计数
    CHECK(core.habits().costs()[n] == default_pair_costs()[n]);
    SpellingHabits again;
    again.open(file.u8string());
    CHECK(std::abs(again.costs()[zh] - core.habits().costs()[zh]) < 1e-3f);
    std::ofstream(file, std::ios::binary) << "# suzu-spelling-habits 1\nzh>z\t5\t9\nzh>z\tnan\t1\n乱码\nch>c\t100\t50\n";
    again.open(file.u8string());
    CHECK(again.costs()[zh] == before && again.costs()[static_cast<size_t>(suzu::logic::spelling::Pair::Ch_C)] > -1.5f);
    std::ofstream(file, std::ios::binary) << "别的格式\nzh>z\t100\t90\n";
    again.open(file.u8string());
    CHECK(again.costs()[zh] == before);
}

void test_rules() {
    namespace sp = suzu::logic::spelling;
    const std::vector<std::string> syl{"zhong", "zong", "xu", "hm"};
    std::vector<std::string> skipped;
    const auto t = sp::compile(kRules, syl, true, &skipped);
    CHECK(skipped.size() == 1 && t.count("hm") == 0);
    auto from = [&](const char * text, uint16_t id) {
        const auto it = t.find(text);
        if (it != t.end()) for (const auto & s : it->second) if (s.syllable == id) return s;
        sp::Source none; none.fuzzy = none.typo = none.abbrev = 9; return none;
    };
    CHECK(from("zhong", 0).exact() && from("xv", 2).exact());
    CHECK(from("zhogn", 0).typo == 1 && from("zhogn", 0).fuzzy == 0);
    CHECK(from("zong", 0).fuzzy == 1 && from("zong", 0).typo == 0 && from("zong", 1).exact());
    CHECK(from("zogn", 0).fuzzy == 1 && from("zogn", 0).typo == 1);
    CHECK(from("z", 1).abbrev == 1 && from("zh", 0).abbrev == 1);
    CHECK(from("zong", 0).pairs == 1u << size_t(sp::Pair::Zh_Z) && from("zong", 1).pairs == 0 && from("z", 1).pairs == 0);
    CHECK(sp::possible("zhang") == (1u << size_t(sp::Pair::Zh_Z) | 1u << size_t(sp::Pair::Ang_An)) && sp::possible("ai") == 0);
    CHECK(sp::possible("zan") == (1u << size_t(sp::Pair::Z_Zh) | 1u << size_t(sp::Pair::An_Ang)));
    CHECK(sp::shorter(sp::Pair::Ing_In) && !sp::shorter(sp::Pair::In_Ing) && !sp::shorter(sp::Pair::N_L));
    CHECK(sp::compile(kRules, syl, false).at("zhogn").front().exact());     // 双拼、九键：是另一种正常写法

    RuleSpelling::Options so;
    so.typo_rules = true;
    Options opt;
    opt.page_size = 9;
    Core core(wide_lexicon(), std::make_shared<RuleSpelling>(names(*wide_lexicon()), kRules, so), opt);
    Session s(core);
    auto first = [&](const std::string & k) { s.key(kEscape, 0); return type(s, k); };
    auto top = [&](const std::string & k) { return first(k).view.candidates.at(0); };
    CHECK(top("zhongguo") == "中国" && top("zhognguo") == "中国" && top("zongguo") == "中国");
    CHECK(top("zong") == "宗" && has(first("zong"), "中"));                  // 模糊音给得出，但不压过原音
    CHECK(top("zg") == "中国" && top("zhg") == "中国");
    CHECK(has(first("diangz"), "点个赞") && has(first("dianz"), "电子"));     // 末尾没打完与简拼一起考虑
    CHECK(has(first("gaq"), "更安全"));
    CHECK(top("xu") == "许" && has(first("xu"), "学"));                      // 音节打全了，“没打完”只作补充
    CHECK(top("daxu") == "大学");                                          // 但比硬拆成“大许”两个字强
    CHECK(top("bia") == "币啊" || top("bia") == "边");
    CHECK(has(first("bia"), "边"));
    CHECK(has(first("zhonghuarenmin"), "中华人民共和国") && top("zhonghuarenmin") == "中华人民");
    CHECK(!has(first("zhongguo"), "中国人民大学中国人民大学"));               // 只打两个音节，不提示长词
    CHECK(top("zhongguorenmindaxuezhongguorenmindaxue") == "中国人民大学中国人民大学");
    const Output whole = first("zhonghuarenmin");
    const auto & c = whole.view.candidates;
    const int at = static_cast<int>(std::find(c.begin(), c.end(), "中华人民共和国") - c.begin());
    const Output done = s.select(whole.view.page_token, at);                // 续词算打完整段
    CHECK(done.commit == "中华人民共和国" && !done.view.policy.composing);
}

// 七种双拼：词库里每个词按方案编码后都能打出来
void test_shuangpin() {
    namespace dp = suzu::logic::shuangpin;
    const auto syl = names(*wide_lexicon());
    for (const auto & d : dp::kSchemes) {
        const auto spelling = shuangpin(syl, d);
        CHECK(spelling->skipped_rules().empty());
        CHECK(spelling->is_key(';') == (std::string_view(d.alphabet).find(';') != std::string_view::npos));
        std::vector<std::string> rules(d.algebra, d.algebra + d.algebra_n);
        std::vector<std::string> code(syl.size());
        for (const auto & [text, from] : suzu::logic::spelling::compile(rules, syl, false))
            for (const auto & f : from) if (text.size() == 2 && code[f.syllable].empty()) code[f.syllable] = text;
        Core core(wide_lexicon(), spelling);
        Session s(core);
        for (const auto & [word, reading] : std::vector<std::pair<std::string, std::vector<std::string>>>{
                 {"中国", {"zhong", "guo"}}, {"更安全", {"geng", "an", "quan"}}, {"大学", {"da", "xue"}}, {"星", {"xing"}}, {"女", {"nv"}}}) {
            std::string keys;
            for (const auto & r : reading) {
                const size_t i = static_cast<size_t>(std::find(syl.begin(), syl.end(), r) - syl.begin());
                CHECK(i < syl.size() && !code[i].empty());
                if (i < syl.size()) keys += code[i];
            }
            s.key(kEscape, 0);
            const Output o = type(s, keys);
            CHECK(has(o, word));
        }
    }
}

void test_paging() {   // 每个同音字都翻得到，不重复；旧页令牌在同一次查询内仍指向原来的字
    Core core(lexicon(), pinyin());
    Session s(core);
    Output o = type(s, "yi");
    const Output page0 = o;
    std::set<std::string> seen;
    size_t n = 0;
    for (;;) {
        for (const auto & c : o.view.candidates) { seen.insert(c); n++; }
        if (o.view.last_page) break;
        o = s.key(kPageDown, 0);
    }
    CHECK(seen.size() == 60 && n == 60);
    CHECK(s.key(kPageDown, 0).view.page_token == o.view.page_token);
    CHECK(s.select(page0.view.page_token, 5).commit.empty());
    CHECK(s.select(page0.view.page_token + 1000, 0).commit.empty());
    CHECK(s.select(page0.view.page_token, 2).commit == page0.view.candidates[2]);
    CHECK(s.select(page0.view.page_token, 2).commit.empty());
}

void test_promote() {
    Core core(lexicon(), pinyin());
    Session s(core);
    const Output o = type(s, "yi");
    const std::string next = [&] { s.key(kPageDown, 0); auto v = s.view().view.candidates; return v[3]; }();
    s.key(kEscape, 0);
    const Output again = type(s, "yi");
    CHECK(s.promote(o.view.query_id, next).view.candidates == again.view.candidates);     // 过期
    CHECK(s.promote(again.view.query_id, next).view.candidates == again.view.candidates); // 已给出的页不动
}

void test_undo_and_receipts() {
    Core core(lexicon(), pinyin());
    Session s(core);
    auto commit = [&] { type(s, "nihao"); return s.key(kSpace, 0).commit_id; };
    const uint64_t a = commit();
    core.receipt(a, true);
    core.receipt(a, true);
    CHECK(core.words().count("你好") == 1);
    const uint64_t b = commit();
    s.key(kBackspace, 0);               // 回执还没到就撤回
    core.receipt(b, true);
    CHECK(core.words().count("你好") == 1);
    const uint64_t c = commit();
    core.receipt(c, false);
    core.receipt(c, true);              // 已经失败的不能再变成功
    core.receipt(12345, true);
    CHECK(core.words().count("你好") == 1);
    Session t(core);                    // 撤回时另有会话正用着这个词
    type(t, "nihao");
    const uint64_t d = commit();
    core.receipt(d, true);
    s.key(kBackspace, 0);
    CHECK(core.words().count("你好") == 1);
    CHECK(t.key(kSpace, 0).commit == "你好");
}

void test_shift() {
    Core core(lexicon(), pinyin());
    Session s(core);
    s.key(kShiftL, 0);
    CHECK(s.key(kShiftL, kRelease).view.policy.ascii);
    CHECK(!s.key('a', 0).handled);
    s.key(kShiftL, 0);
    s.key('A', kShift);                 // 按住 Shift 打字，不切换
    CHECK(s.key(kShiftL, kRelease | kShift).view.policy.ascii);
    s.key(kShiftL, 0);
    CHECK(!s.key(kShiftL, kRelease).view.policy.ascii);
    type(s, "woxiangqu");
    s.select(s.view().view.page_token, 0);
    s.key(kEscape, 0);
    CHECK(!s.key('c', kControl).handled && !s.key('A', kShift).handled);
}

void test_caps() {
    Core core(lexicon(), pinyin());
    Session s(core);
    type(s, "nihao");
    Output o = s.key(kCapsLock, 0);              // 组字中开大写：丢掉编码，进英文，键交还系统
    CHECK(!o.handled && o.commit.empty() && !o.view.policy.composing && o.view.policy.ascii);
    CHECK(!s.key('A', kLock).handled && !s.key(kBackspace, kLock).handled);
    o = s.key(kCapsLock, kLock);
    CHECK(!o.handled && !o.view.policy.ascii && s.key('n', 0).handled);
    s.key(kEscape, 0);
    s.key(kShiftL, 0);
    s.key(kShiftL, kRelease);                    // 用 Shift 进的英文，关大写后仍是英文
    CHECK(s.key(kCapsLock, 0).view.policy.ascii && s.key(kCapsLock, kLock).view.policy.ascii);
}

Options with_punct() {
    Options o;
    o.start_keys = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    o.punct.digit_separators = ",.:";
    o.punct.half = {{',', {Punct::Commit, {"，"}}}, {'.', {Punct::Commit, {"。"}}}, {':', {Punct::Commit, {"："}}}, {'"', {Punct::Pair, {"“", "”"}}}, {'/', {Punct::Choose, {"、", "/", "÷"}}}};
    o.punct.full = o.punct.half;
    o.punct.full[' '] = {Punct::Commit, {"　"}};
    o.recognizer.add("calc", "^cC.+");
    o.recognizer.add("email", "^[A-Za-z][-_.0-9A-Za-z]*@.*$");
    o.recognizer.add("坏规则", "([");
    return o;
}

void test_punct() {
    Core core(lexicon(), pinyin(), with_punct());
    Session s(core);
    auto keys = [&](const std::string & k) {           // 依次按键，拼出宿主里的文字：没处理的可见字符由宿主自己插入
        std::string doc;
        for (char c : k) {
            const Output o = s.key(static_cast<unsigned char>(c), 0);
            doc += o.commit;
            if (!o.handled) doc += c;
        }
        return doc;
    };
    CHECK(keys(",.") == "，。" && keys("\"\"\"") == "“”“" && keys("\"") == "”");
    CHECK(keys("nihao,") == "你好，" && keys("nihao!") == "你好!");      // 表里没有的标点原样接上
    CHECK(!s.key('!', 0).handled);
    CHECK(keys("3.14 ") == "3.14 " && keys("3,,") == "3，" && keys("3.") == "3");
    CHECK(s.view().view.policy.composing && s.view().view.candidates.empty());
    CHECK(keys("ni") == "。" && s.view().view.rest == "ni");            // 接拼音：恢复中文标点
    CHECK(keys(" ") == "你" && keys("5:") == "5" && s.key(kReturn, 0).commit == ":");
    CHECK(keys("5,") == "5" && s.key(kBackspace, 0).commit.empty() && !s.view().view.policy.composing);
    CHECK(keys("/") .empty() && s.view().view.candidates.size() == 3);   // 多种写法：列出来选
    CHECK(keys("/ ") == "/" && keys("/2") == "/" && keys("///") .empty() && keys("ni") == "÷");
    CHECK(s.view().view.rest == "ni" && keys("/") == "你" && s.view().view.candidates.size() == 3);
    CHECK(s.key(kSpace, 0).commit == "、");
    Switches w;
    w.full_shape = true;
    const uint64_t v0 = s.view().view.policy.version;
    CHECK(s.set_switches(w).view.policy.version != v0 && s.key(kSpace, 0).commit == "　");
    keys("/");
    w.ascii_punct = true;
    CHECK(!s.set_switches(w).view.policy.composing && keys(",7 ") == "，７　" && keys("nihao,") == "你好，");
    w.ascii = true;
    s.set_switches(w);
    CHECK(keys("aZ ~") == "ａＺ　～" && !s.key(kReturn, 0).handled && !s.key('c', kControl).handled);   // 英文状态下的全角
    w = {};
    w.ascii_punct = true;
    CHECK(!s.set_switches(w).view.policy.composing && !s.key(',', 0).handled && keys("nihao,") == "你好,");
    s.set_switches({});
    // 计算式、邮箱：数字和符号属于编码，不查词
    CHECK(keys("cC1+2,").empty() && s.view().view.rest == "cC1+2," && s.view().view.candidates.empty());
    CHECK(s.key(kReturn, 0).commit == "cC1+2,");
    CHECK(keys("ni@qu.1").empty() && s.view().view.candidates.empty() && s.key(kSpace, 0).commit == "ni@qu.1");
    CHECK(keys("Ani").empty() && s.view().view.rest == "Ani");
    s.key(kEscape, 0);
    keys("yi");
    const std::string second = s.view().view.candidates[1];
    CHECK(s.key(kKeypad0 + 2, 0).commit == second);                    // 组合中的小键盘数字照样选词
}

void test_latin() {    // 中英连写
    Options o;
    o.page_size = 9;
    const auto spans = [](const std::string & code, uint32_t from, bool lower) {
        std::vector<Latin> v;
        const auto add = [&](const std::string & w, const char * text, bool sure) {
            for (size_t p = code.find(w, from); p != std::string::npos; p = code.find(w, p + 1))
                v.push_back({static_cast<uint32_t>(p), static_cast<uint32_t>(p + w.size()), text, sure ? -8.f : -2.f, sure});
        };
        add("Hello", "Hello", true);
        add("Hello", "hello", true);
        if (lower) { add("hello", "hello", false); add("nihao", "nihao", false); }
        return v;
    };
    o.latin = spans;
    o.start_keys = "H";
    Core core(lexicon(), pinyin(), o);
    Session s(core);
    const auto top = [&](const std::string & k) { s.key(kEscape, 0); const Output r = type(s, k); return r.view.candidates.empty() ? std::string() : r.view.candidates[0]; };
    CHECK(top("nihaoHello") == "你好Hello" && has(s.view(), "你好hello") && has(s.view(), "你好"));
    CHECK(s.view().view.cuts == std::vector<uint32_t>({2, 5, 10}));
    CHECK(top("Hellonihao") == "Hello你好" && top("nihaoHelloHello") == "你好HelloHello" && top("xianHellowo") == "先Hello我");
    CHECK(top("wo'Hello'qu") == "我Hello去");
    CHECK(top("nihaohello").find("hello") == std::string::npos);            // 没有会话设置时只认大写
    CHECK(top("nihaqHello").find("Hello") == std::string::npos);            // 两边拼不通：不硬凑
    top("nihaoHello");
    Output r = s.key(kSpace, 0);
    CHECK(r.commit == "你好Hello");
    core.receipt(r.commit_id, true);
    CHECK(core.words().count("你好Hello") == 0);                            // 整句不当作新词
    top("Hellonihao");                                                     // 先选英文，再选后面的
    for (int i = 0; i < 20 && s.highlighted()->text != "Hello"; i++) s.key(kDown, 0);
    CHECK(s.key(kSpace, 0).view.picked == "Hello" && s.view().view.candidates[0] == "你好");
    CHECK(s.key(kSpace, 0).commit == "Hello你好" && core.words().count("Hello你好") == 0);

    // 全小写的：能不靠简拼接到末尾才认；本来就拼得完时另加代价
    RuleSpelling::Options so;
    std::vector<std::string> v;
    for (uint16_t i = 0; i < lexicon()->syllable_count(); i++) v.push_back(lexicon()->syllable(i));
    const RuleSpelling abbr(v, {"abbrev/^([a-z]).+$/$1/"}, so), full(v, {}, so);
    const PairCosts none{};
    const auto parse = [&](const RuleSpelling & sp, const std::string & code) { return sp.parse(code, 0, none, spans(code, 0, true)); };
    auto g = parse(abbr, "wohello");
    CHECK(g.reach == 7 && g.latin.size() == 1 && g.latin[0].score == -2.f);
    const auto initial = std::find_if(g.out[0].begin(), g.out[0].end(), [](const SyllableEdge & e) { return e.match == Match::Abbrev; });
    CHECK(initial == g.out[0].end() || initial->cost <= so.costs.beside);
    CHECK(parse(abbr, "whello").latin.empty() && parse(full, "whello").latin.empty() && parse(full, "wohellom").latin.empty());
    CHECK(parse(full, "wohellom").reach == 2);
    g = parse(abbr, "wonihao");
    CHECK(g.latin.size() == 1 && g.latin[0].score == -2.f + so.costs.latin);
    CHECK(parse(abbr, "nihao").latin.empty());                              // 整段就是一个词的归文字表管
    g = parse(abbr, "woHelloq");                                            // 带大写的允许旁边是简拼
    CHECK(g.reach == 8 && g.latin.size() == 2);
}

void test_extras() {   // 拼音之外的候选：位置、学习、辅码、上屏注释
    Options o = with_punct();
    o.aux_key = '`';
    o.extras = [](const std::string & code, const std::string & tag) {
        std::vector<Extra> v;
        const auto add = [&](const char * text, Extra::Place p, Candidate::Kind k, const char * comment) {
            v.emplace_back();
            v.back().cand.text = text;
            v.back().cand.kind = k;
            v.back().cand.comment = comment;
            if (k == Candidate::Kind::Table) { v.back().cand.word = {"/" + code, text}; v.back().cand.parts = {v.back().cand.word}; }
            v.back().place = p;
        };
        if (tag == "calc") add("算", Extra::Place::Front, Candidate::Kind::Symbol, "");
        if (code == "nihao") {
            add("nihaos", Extra::Place::Tail, Candidate::Kind::Table, "");
            add("Nihao", Extra::Place::Exact, Candidate::Kind::Table, "英文");
            add("短语", Extra::Place::Front, Candidate::Kind::Symbol, "");
        }
        if (code == "nih") add("nihil", Extra::Place::Tail, Candidate::Kind::Table, "");
        if (code == "xiangq") for (const char * t : {"想去 A", "想去 B"}) add(t, Extra::Place::Late, Candidate::Kind::TableMore, "");
        return v;
    };
    Core core(lexicon(), pinyin(), o);
    Session s(core);
    const auto at = [&](const std::string & text) {
        const auto v = s.lookup("nihao", 0, 1);        // 另查一段时不带
        CHECK(!v.empty() && v[0].text == "你好");
        const auto c = s.view().view.candidates;
        return static_cast<int>(std::find(c.begin(), c.end(), text) - c.begin());
    };
    type(s, "nihao");
    CHECK(at("短语") == 0 && at("你好") == 1 && at("Nihao") == 2 && at("nihaos") == 3);
    s.key(kEscape, 0);
    type(s, "xiangq");                                                 // 混合词的英文还没打到：在拼音词之后，只留一个
    {
        const auto v = s.list(0, 200);
        const auto of = [&](const char * t) { return std::find_if(v.begin(), v.end(), [&](const auto & c) { return c.first == t; }) - v.begin(); };
        CHECK(of("想去") == 0 && of("想去 A") > 0 && of("想去 A") < static_cast<std::ptrdiff_t>(v.size()) && of("想去 B") == static_cast<std::ptrdiff_t>(v.size()));
    }
    s.key(kEscape, 0);
    type(s, "nihao");
    Output r = s.select(s.view().view.page_token, 2);
    CHECK(r.commit == "Nihao");
    core.receipt(r.commit_id, true);
    type(s, "nihao");
    CHECK(at("短语") == 0 && at("Nihao") == 1 && at("你好") == 2);       // 用过的提到没用过的拼音候选之前
    CHECK(s.view().view.cuts == std::vector<uint32_t>({2, 5}) || s.view().view.cuts == std::vector<uint32_t>({5}));
    s.highlight(s.view().view.page_token, 1);
    CHECK(s.view().view.cuts == std::vector<uint32_t>({5}));
    CHECK(s.key(kReturn, kControl | kShift).commit == "英文" && !s.view().view.policy.composing);
    type(s, "nihao");
    CHECK(s.key(kReturn, kControl | kShift).commit.empty() && s.view().view.policy.composing);   // 没有注释：吃掉，不动
    s.forget(s.view().view.page_token, 1);
    CHECK(at("你好") == 1 && at("Nihao") == 2);
    s.key(kEscape, 0);
    type(s, "nihao`ab");
    CHECK(s.view().view.rest == "nihao`ab" && at("你好") == 0 && !has(s.view(), "短语") && s.preview() == "你好");
    CHECK(s.key(kSpace, 0).commit == "你好");                             // 辅码不上屏
    type(s, "nihao`ab");
    for (int i = 0; i < 20 && s.highlighted()->text != "你"; i++) s.key(kDown, 0);
    CHECK(s.preview() == "你hao" && s.key(kSpace, 0).view.rest == "hao");
    CHECK(s.key('`', 0).view.rest == "hao`" && at("好") == 0);
    s.key(kEscape, 0);
    CHECK(!s.key('`', 0).handled);

    // 用过一次的英文词不会一直占着首位：很久没用，就回到常用的拼音词后面
    Core other(lexicon(), pinyin(), o);
    Session q(other);
    const auto first = [&] {
        type(q, "nihao");
        const auto c = q.view().view.candidates;
        const bool en = std::find(c.begin(), c.end(), "Nihao") < std::find(c.begin(), c.end(), "你好");
        CHECK(std::any_of(c.begin(), c.end(), [](const auto & t) { return t == "Nihao"; }));
        q.key(kEscape, 0);
        return en;
    };
    type(q, "nihao");
    r = q.select(q.view().view.page_token, 2);
    CHECK(r.commit == "Nihao");
    other.receipt(r.commit_id, true);
    CHECK(first());
    for (int i = 0; i < 3000; i++) {
        type(q, "xiangqu");
        other.receipt(q.select(q.view().view.page_token, 1).commit_id, true);
    }
    CHECK(!first());
}

void test_caret() {
    Core core(lexicon(), pinyin(), with_punct());
    Session s(core);
    using V = std::vector<uint32_t>;
    auto caret = [&] { return s.view().view.caret; };
    Output o = type(s, "woxiangqu");
    CHECK(o.view.caret == 9 && o.view.cuts == (V{2, 7, 9}) && o.view.highlighted == 0);
    o = s.key(kLeft, kShift);
    CHECK(o.view.caret == 7 && o.view.candidates[0] == "我想" && o.view.rest == "woxiangqu");
    CHECK((s.key(kTab, kShift), caret() == 2) && (s.key(kTab, 0), caret() == 7) && (s.key(kRight, kAlt), caret() == 9));
    CHECK((s.key(kRight, kControl), caret() == 2));                      // 到头后转到另一端
    CHECK((s.key(kLeft, 0), caret() == 1) && (s.key(kLeft, 0), s.key(kLeft, 0), caret() == 0));
    CHECK(s.view().view.candidates[0] == "我想去");                       // 光标在最前面：给整段的候选
    s.key(kEnd, 0);
    s.set_caret(2);
    o = s.key(kSpace, 0);                                                // 选完光标前的一段，接着选后面的
    CHECK(o.view.picked == "我" && o.view.rest == "xiangqu" && o.view.caret == 7 && o.view.candidates[0] == "想去");
    CHECK(o.view.cuts == (V{5, 7}));
    o = s.key(kLeft, 0);
    CHECK(o.view.caret == 6);
    CHECK((s.key(kHome, 0), caret() == 0) && s.view().view.picked == "我");
    o = s.key(kLeft, 0);                                                 // 越过已选的一段：重新打开它
    CHECK(o.view.picked.empty() && o.view.caret == 1 && o.view.rest == "woxiangqu");
    s.key(kEnd, 0);
    CHECK((s.key(kBackspace, kControl), s.view().view.rest == "woxiang"));
    s.set_caret(2);
    CHECK((s.key('n', 0), s.key('i', 0), s.view().view.rest == "wonixiang") && caret() == 4);
    CHECK((s.key(kBackspace, 0), s.key(kBackspace, 0), s.key(kDelete, 0), s.view().view.rest == "woiang") && caret() == 2);
    s.key('x', 0);
    CHECK(s.key(',', 0).commit == "我想，");                             // 光标在中间也从头上屏到底
    type(s, "nihaowo");
    CHECK(s.key(kReturn, kControl).commit == "ni hao wo");
    // 逐段退回
    type(s, "woxiangqu");
    s.set_caret(2); s.key(kSpace, 0); s.set_caret(5); s.key(kSpace, 0);
    CHECK(s.view().view.picked.size() == 6 && s.view().view.rest == "qu");
    CHECK((s.key(kBackspace, 0), s.view().view.picked == "我") && (s.key(kBackspace, 0), s.view().view.rest == "woxiangqu"));
    s.key(kEscape, 0);
    // 高亮
    o = type(s, "yi");
    const auto page = o.view.candidates;
    s.key(kDown, 0);
    CHECK(s.view().view.highlighted == 1 && (s.key(kUp, 0), s.key(kUp, 0), s.view().view.highlighted == 0));
    CHECK((s.highlight(o.view.page_token, 3), s.view().view.highlighted == 3));
    CHECK((s.key('=', 0), s.view().view.page == 1 && s.view().view.highlighted == 3) && (s.key('-', 0), s.view().view.page == 0));
    CHECK(!s.key(kKeypadSubtract, 0).view.policy.composing);             // 小键盘的减号是标点，不翻页
    type(s, "yi"); s.highlight(s.view().view.page_token, 3);
    CHECK(s.key(kSpace, 0).commit == page[3]);
    // 切分跟着高亮的候选走
    o = type(s, "xian");
    const int xian = static_cast<int>(std::find(o.view.candidates.begin(), o.view.candidates.end(), "先") - o.view.candidates.begin());
    const int xi_an = static_cast<int>(std::find(o.view.candidates.begin(), o.view.candidates.end(), "西安") - o.view.candidates.begin());
    CHECK(s.highlight(o.view.page_token, xian).view.cuts == (V{4}) && s.highlight(o.view.page_token, xi_an).view.cuts == (V{2, 4}));
    // Ctrl+Delete 删除高亮的用户词
    s.key(kEscape, 0);
    core.words().learn({"wo qu", "窝去"}, {});
    for (const auto & c : s.lookup("woqu", 0, 20)) CHECK((c.own > 0) == (c.text == "窝去") && c.own >= 0);   // 只有用过的词带个人词频
    o = type(s, "woqu");
    const auto mine = std::find(o.view.candidates.begin(), o.view.candidates.end(), "窝去");
    CHECK(mine != o.view.candidates.end());
    s.highlight(o.view.page_token, static_cast<int>(mine - o.view.candidates.begin()));
    CHECK(!has(s.key(kDelete, kControl), "窝去") && core.words().count("窝去") == 0);
}

void spill(const fs::path & p, const std::string & s) { std::ofstream(p, std::ios::binary | std::ios::trunc) << s; }

void test_grammar_file() {
    std::string err;
    const fs::path p = g_dir / "bad.gram";
    CHECK(!Grammar::open((g_dir / "none.gram").u8string(), &err));
    spill(p, "");
    CHECK(!Grammar::open(p.u8string(), &err));
    std::string h = "Rime::Grammar/1.0";
    h.resize(44, '\0');
    h[36] = 100; h[40] = 4;                                    // 声称有 100 个单元，实际没有
    spill(p, h);
    CHECK(!Grammar::open(p.u8string(), &err));
}

void test_random_keys() {   // 任何按键顺序下：组合可清空、区间合法、上屏后不留东西、预判与实际一致
    Core core(lexicon(), pinyin(), with_punct());
    Session a(core), b(core);
    std::mt19937 rnd(136);
    const int keys[] = {'/','.','"','@','C',kRight,kUp,kDown,kHome,kEnd,kDelete,kCapsLock,kKeypad0 + 1,kKeypadEnter,kReturn,'w','o','x','i','a','n','g','q','u','y','h','\'','A',',','1','2','5','9',kSpace,kBackspace,kReturn,
                        kEscape,kPageUp,kPageDown,kShiftL,kLeft,kTab};
    for (int i = 0; i < 60000; i++) {
        Session & s = rnd() % 4 ? a : b;
        const Output before = s.view();
        Output o;
        const unsigned what = rnd() % 100;
        const int key = rnd() % 3 ? "woxiangquyinihao"[rnd() % 16] : keys[rnd() % std::size(keys)];
        if (what < 88) {
            const int mods = key == kShiftL && rnd() % 2 ? kRelease : rnd() % 40 == 0 ? kControl : key >= kTab && rnd() % 3 == 0 ? (rnd() % 2 ? kShift : kAlt) : 0;
            o = s.key(key, mods);
            CHECK(o.handled == decide_key(before.view.policy, key, mods));
        } else if (what == 88) { Switches w = s.switches(); (rnd() % 2 ? w.ascii_punct : w.full_shape) ^= true; o = s.set_switches(w); }
        else if (what == 89) o = s.set_caret(rnd() % 12);
        else if (what == 90) o = s.highlight(before.view.page_token, static_cast<int>(rnd() % 6));
        else if (what < 96) o = s.select(before.view.page_token - rnd() % 2, static_cast<int>(rnd() % 6));
        else if (what < 98) o = s.forget(before.view.page_token, static_cast<int>(rnd() % 5));
        else o = s.blur(static_cast<Blur>(rnd() % 3));
        CHECK(o.commit.empty() == (o.commit_id == 0));
        if (o.commit_id) {
            CHECK(o.view.picked.empty() && o.view.rest.size() <= 1);   // 上屏后至多接着留下刚按的那个键
            CHECK(o.view.policy.composing || (o.view.rest.empty() && o.view.candidates.empty()));
            if (rnd() % 8) core.receipt(o.commit_id, rnd() % 8 != 0);
        }
        CHECK(o.view.policy.composing || o.view.rest.empty());
        CHECK(o.view.caret <= o.view.rest.size() && std::is_sorted(o.view.cuts.begin(), o.view.cuts.end()));
        CHECK(o.view.cuts.empty() || o.view.cuts.back() <= (o.view.caret ? o.view.caret : o.view.rest.size()));
        CHECK((o.view.highlighted < 0) == o.view.candidates.empty() && o.view.highlighted < static_cast<int>(std::max<size_t>(1, o.view.candidates.size())));
        if (g_failed) return;
    }
    a.key(kEscape, 0);
    CHECK(!a.view().view.policy.composing);
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    g_dir = fs::u8path(argv[1]);
    fs::remove_all(g_dir);
    fs::create_directories(g_dir);
    test_scorer();
    test_ambiguous_code();
    test_spelling();
    test_rules();
    test_habits();
    test_shuangpin();
    test_paging();
    test_promote();
    test_undo_and_receipts();
    test_shift();
    test_caps();
    test_punct();
    test_extras();
    test_latin();
    test_caret();
    test_grammar_file();
    test_random_keys();
    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
