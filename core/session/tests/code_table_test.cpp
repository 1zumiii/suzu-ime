// 码表方案：随包的五笔 86、另一种规则的方案只放数据就能用、临时拼音与混输。
#include "session_fixture.h"

#include <chrono>

#include "session/code_schemes.h"

namespace {

std::string g_shared;

struct Typed { std::string committed; input::Output last; };
// 依次按键，收齐途中自动上屏的文字。空格用 _ 表示
Typed press(session::PipelineSession & s, const std::string & keys) {
    Typed t{{}, s.view()};
    for (char c : keys) {
        t.last = s.key(c == '_' ? ' ' : static_cast<unsigned char>(c), 0);
        t.committed += t.last.commit;
    }
    return t;
}
std::string sent(Fixture & f, const std::string & keys) {
    auto s = f.make();
    return press(s, keys).committed;
}

session::CodeScheme load(const std::string & id, const fs::path & user) {
    std::vector<config::Source> seen;
    std::string err;
    auto c = session::load_code_scheme(id, user.u8string(), g_shared, (user / "index").u8string(), &seen, &err);
    if (!c.table) std::fprintf(stderr, "%s：%s\n", id.c_str(), err.c_str());
    return c;
}

void wubi() {
    Fixture f("wubi");
    const auto c = load("wubi86", fs::u8path(f.env.user_dir));
    CHECK(c.table && c.name == "五笔 86");
    if (!c.table) return;
    f.core->set_table(c.table);
    auto s = f.make();

    auto t = press(s, "q");
    CHECK(top(t.last) == "我" && t.last.view.policy.composing);
    t = press(s, "_");
    CHECK(t.committed == "我" && !t.last.view.policy.composing);
    t = press(s, "wq");
    CHECK(top(t.last) == "你" && t.last.view.candidates.size() > 1 && t.last.view.comments[0].empty() && t.last.view.comments[1].size() == 1);   // 后面是没打完的，只写还差的编码
    press(s, "_");

    CHECK(sent(f, "wqvb_") == "你好" && sent(f, "wqvb2") == "您好");      // 有重码：等着选
    CHECK(sent(f, "khlg_") == "中国" && sent(f, "ggtt_") == "五笔");
    CHECK(sent(f, "wqvbq") == "你好");                                    // 第五码顶字
    CHECK(sent(f, "wqvbq_") == "你好我");
    CHECK(sent(f, "q,") == "我，");                                       // 标点把首选顶上去
    CHECK(sent(f, "rq_") == c.table->lookup("rq")[0].text);               // rq 是编码，不触发日期

    const auto row = [&](const char * code, const char * text) {
        const auto h = c.table->lookup(code);
        for (size_t i = 0; i < h.size(); i++) if (h[i].text == text) return static_cast<int>(i);
        return -1;
    };
    CHECK(row("tmwy", "微信") == 0 && row("fxdc", "二维码") >= 0);
    CHECK(!c.table->hint("䶮").empty() && !c.table->hint("㸆").empty());   // 极点没有的规范汉字，从补字文件来
    CHECK(row("sdhh", "顶上") == 0 && row("sdhh", "SD卡") > 0);

    // 四码唯一：不用空格
    auto u = f.make();
    std::string only;
    for (const char * code : {"yyyg", "adwk", "sgna", "imqn", "tfnj", "udfh"}) {
        const auto h = c.table->lookup(code);
        if (h.size() == 1) { only = h[0].text; t = press(u, code); CHECK(t.committed == only && !t.last.view.policy.composing); }
    }
    CHECK(!only.empty());

    // 四码打空：编码留着，下一码重新开始
    t = press(u, "aaa");
    CHECK(!t.last.view.pinyin_key);
    t = press(u, "x");
    CHECK(t.last.view.candidates.empty() && t.committed.empty() && t.last.view.pinyin_key == 'z');   // 提示可以改用拼音
    t = press(u, "q");
    CHECK(t.committed.empty() && t.last.view.raw == "q" && top(t.last) == "我" && !t.last.view.pinyin_key);
    u.key(input::kEscape, 0);
    press(u, "aaax");
    t = press(u, "znihao");                                               // 照提示做
    CHECK(top(t.last) == "你好" && !t.last.view.pinyin_key);
    u.key(input::kEscape, 0);
    t = press(u, "wqq");
    u.key(input::kBackspace, 0);
    CHECK(top(u.view()) == "你");
    u.key(input::kEscape, 0);
    CHECK(!u.view().view.policy.composing);

    // 次序固定：模型再喜欢别的也不动
    f.ai.context = "今天去";
    f.ai.favour = {{"您好", 50}, {"你好", -50}};
    CHECK(sent(f, "wqvb_") == "你好");
    CHECK(f.core->words().size() == 0);                                   // 码表的词不进拼音用户词
}

void borrowed_pinyin() {
    Fixture f("borrow");
    f.core->set_table(load("wubi86", fs::u8path(f.env.user_dir)).table);
    auto s = f.make();
    auto t = press(s, "z");
    CHECK(t.last.view.policy.composing && t.last.view.candidates.empty());
    t = press(s, "nihao");
    CHECK(top(t.last) == "你好" && t.last.view.raw == "nihao" && t.last.view.comments[0].find("wqvb") != std::string::npos);
    CHECK(press(s, "_").committed == "你好");
    CHECK(press(s, "zhao").last.view.comments[0] == "vb vbg  女子");      // 单字还带着拆字
    s.key(input::kEscape, 0);
    CHECK(top(press(s, "q").last) == "我");                               // 打完回到五笔
    s.key(input::kEscape, 0);
    press(s, "zn");
    s.key(input::kBackspace, 0);
    CHECK(!s.view().view.policy.composing && top(press(s, "q").last) == "我");
    CHECK(sent(f, "zni1") == "你");
}

void mixed() {
    Fixture f("mixed");
    f.core->set_table(load("wubi86", fs::u8path(f.env.user_dir)).table, true);
    CHECK(sent(f, "nihao_") == "你好");
    CHECK(sent(f, "gongshi_") == "公式");
    CHECK(sent(f, "wqvbq_") == "你好我");                                 // 读不成拼音的照样顶字
    auto s = f.make();
    auto t = press(s, "gong");
    CHECK(has(t.last, "公"));
}

// 打一串并让宿主确认每次上屏，学习才会发生
void learn(session::PipelineSession & s, const std::string & keys) {
    for (char c : keys) {
        const auto o = s.key(c == '_' ? ' ' : static_cast<unsigned char>(c), 0);
        if (o.commit_id) s.receipt(o.commit_id, true);
    }
}

void made_words() {
    Fixture f("made");
    const auto table = load("wubi86", fs::u8path(f.env.user_dir)).table;
    CHECK(table->encode("人工智能") == "watc" && table->encode("大模型") == "dsga" && table->encode("中国") == "khlg");
    f.core->set_table(table);
    auto & words = f.core->code_words();
    auto & made = f.core->code_made();
    auto s = f.make();
    CHECK(!has(press(s, "watc").last, "人工智能"));
    s.key(input::kEscape, 0);
    learn(s, "w_a_tdkjce_");                                             // 逐字打一遍
    CHECK(made.find({"watc", "人工智能"}) && !made.find({"wwaa", "人工"}) && words.size() == 0);   // “人工”码表里有，不必造
    const auto base = table->lookup("watc");
    auto t = press(s, "watc");
    CHECK(t.committed.empty() && t.last.view.candidates.size() == base.size() + 1 && t.last.view.candidates.back() == "人工智能");   // 排在码表的后面，没选过的不自动上屏
    learn(s, std::to_string(base.size() + 1));
    CHECK(words.find({"watc", "人工智能"}) && words.find({"watc", "人工智能"})->c == 1);
    if (base.empty()) { t = press(s, "watc"); CHECK(t.committed == "人工智能"); }   // 选过一次，唯一时就自动上屏

    // 编码已被码表里唯一的词占着：照样自动上屏，新词在差一码时能选到，选过以后才与它并列
    std::string code;
    for (const char * c : {"khlg", "udfh", "ymqr", "tmwy", "sgna", "wtkg"}) if (table->lookup(c).size() == 1) { code = c; break; }
    CHECK(!code.empty());
    const std::string only = table->lookup(code)[0].text;
    made.learn({code, "测试词"}, {});
    CHECK(press(s, code).committed == only);
    made.learn({code, "测试词"}, {});
    press(s, code.substr(0, 3));
    bool near = false;
    for (const auto & [text, comment] : s.list(0, 100)) near = near || (text == "测试词" && comment == code.substr(3));
    CHECK(near);
    s.key(input::kEscape, 0);
    words.learn({code, "测试词"}, {});
    t = press(s, code);
    CHECK(t.committed.empty() && top(t.last) == only && has(t.last, "测试词"));
    s.key(input::kDown, 0);
    s.key(input::kDelete, input::kControl);                               // 删掉就不再出现，也不会再造回来
    CHECK(words.find({code, "测试词"})->c < 0 && made.find({code, "测试词"})->c < 0);
    s.key(input::kEscape, 0);
    CHECK(press(s, code).committed == only);

    // 标点隔开的不算连着；中间用拼音打的也算
    made.clear();
    learn(s, "w_a_,tdkjce_");
    CHECK(!made.find({"watc", "人工智能"}));
    learn(s, ",wqvb_zgong_");
    CHECK(made.find({table->encode("你好公"), "你好公"}));
    CHECK(f.core->words().size() == 1 && f.core->phrases().size() == 0);  // 拼音的用户词只有“公”，没有混进五笔的编码

    // 上屏后马上删掉：造的词一起撤回
    made.clear();
    learn(s, ",q_wqvb_");
    CHECK(made.size() == 1);
    s.key(input::kBackspace, 0);
    CHECK(made.size() == 0);

    learn(s, ",khk_copa1");                                               // 码表里的符号、字母不参与造词
    CHECK(made.size() == 0);

    // 关掉造词：不再记，也不出
    f.core->use_codes(false, false);
    learn(s, ",w_a_tdkjce_");
    CHECK(made.size() == 0);
}

void adjusted_order() {
    Fixture f("order");
    const auto table = load("wubi86", fs::u8path(f.env.user_dir)).table;
    f.core->set_table(table);
    auto s = f.make();
    learn(s, "wqvb2wqvb2wqvb2");
    CHECK(top(press(s, "wqvb").last) == "你好" && f.core->code_words().size() == 0);   // 默认不调频
    s.key(input::kEscape, 0);
    f.core->use_codes(true, true);
    learn(s, "wqvb2");
    CHECK(top(press(s, "wqvb").last) == "你好");                          // 偶尔选一次不动
    s.key(input::kEscape, 0);
    learn(s, "wqvb2");
    CHECK(top(press(s, "wqvb").last) == "您好");
    s.key(input::kEscape, 0);
    learn(s, "w2w2w2");
    CHECK(top(press(s, "w").last) == "人");                               // 简码的次序不动
}

// 规则与五笔不同的方案：编码含符号、不限码长、按正则自动上屏、反引号引导拼音。只写两个文件
void others() {
    Fixture f("others");
    const fs::path dir = fs::u8path(f.env.user_dir) / "tables";
    fs::create_directories(dir);
    std::ofstream(dir / "cang.schema.yaml", std::ios::binary) <<
        "schema:\n  name: 试验\nengine:\n  translators:\n    - script_translator@fan\nfan:\n  prefix: \"`\"\n"
        "speller:\n  alphabet: \"abcdefghijklmnopqrstuvwxyz;\"\n  auto_select: true\ntranslator:\n  dictionary: cang\n  enable_completion: true\n";
    std::ofstream(dir / "cang.dict.yaml", std::ios::binary) <<
        "---\nname: cang\nsort: original\ncolumns:\n  - code\n  - text\n...\na\t日\na\t曰\naa\t昌\nab;\t明\nx\t重\n";
    std::ofstream(dir / "fix.schema.yaml", std::ios::binary) <<
        "schema: {name: 正则}\nspeller: {max_code_length: 4, auto_select: true, auto_select_pattern: \"^;.$|^.{4}$\", alphabet: \"abcd;\", initials: \"abcd;\", auto_clear: auto}\n"
        "translator: {dictionary: fix}\n";
    std::ofstream(dir / "fix.dict.yaml", std::ios::binary) << "---\nname: fix\n...\n快\t;a\t5\n字\tab\t5\n词\tabcd\t5\n语\tabcd\t3\n";
    std::ofstream(dir / "bad.schema.yaml", std::ios::binary) << "schema: {name: 缺码表}\n";

    const auto list = session::list_code_schemes(f.env.user_dir, g_shared);
    CHECK(list.size() == 4 && list[1].id == "cang" && list[1].name == "试验" && list[1].pinyin_key == '`' && list[3].id == "wubi86" && list[3].pinyin_key == 'z' && !list[2].pinyin_key);
    f.core->set_table(load("cang", fs::u8path(f.env.user_dir)).table);
    CHECK(sent(f, "a_") == "日" && sent(f, "a2") == "曰");
    CHECK(sent(f, "ab;") == "明");                                        // 唯一就上屏，分号是编码
    CHECK(sent(f, "aaa_") == "昌日");                                     // 接不下去时上屏前面的
    CHECK(sent(f, "`nihao_") == "你好");
    f.core->set_table(load("fix", fs::u8path(f.env.user_dir)).table);
    CHECK(sent(f, ";a") == "快" && sent(f, "ab") == "" && sent(f, "ab_") == "字" && sent(f, "abcd2") == "语");
    auto s = f.make();
    CHECK(!press(s, "dd").last.view.policy.composing);                    // auto：打空立即清掉
    std::vector<config::Source> seen;
    std::string err;
    CHECK(!session::load_code_scheme("bad", f.env.user_dir, g_shared, f.env.user_dir, &seen, &err).table && !err.empty());
    CHECK(!session::load_code_scheme("../x", f.env.user_dir, g_shared, f.env.user_dir, &seen, &err).table);
}

}  // namespace

int main(int argc, char ** argv) {
    g_dir = fs::u8path(argc > 1 ? argv[1] : "code_table_test");
    g_shared = argc > 2 ? argv[2] : "shared";
    std::error_code ec;
    fs::remove_all(g_dir, ec);
    fs::create_directories(g_dir);
    wubi();
    borrowed_pinyin();
    mixed();
    made_words();
    adjusted_order();
    others();
    if (!g_failed) std::puts("码表方案测试通过");
    return g_failed ? 1 : 0;
}
