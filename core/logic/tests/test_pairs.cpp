// 个人词对、纠错记忆、基础词对表与最近使用的单测（逐条移植自原 Lua 测试 pairs_test）
#include "test_util.h"

#include <cmath>
#include <cstdlib>

#include "logic/clock.h"
#include "logic/files.h"
#include "logic/personal_pairs.h"
#include "logic/recent_words.h"

using namespace suzu::logic;

namespace {
int count_lines(const t::fs::path & p) {
    std::vector<std::string> l;
    if (!read_lines(p.string(), l)) return -1;
    return static_cast<int>(l.size());
}
std::vector<std::string> run(const RecentWords & rw, const std::string & code, const std::vector<std::string> & texts) {
    std::vector<Cand> buf;
    for (auto & s : texts) { Cand c; c.text = s; c.type = "phrase"; buf.push_back(c); }
    RankHints h;
    std::vector<int> order;
    rw.filter(code, buf, {}, h, order);
    std::vector<std::string> out;
    for (int i : order) out.push_back(texts[i]);
    return out;
}
std::string join(const std::vector<std::string> & v) {
    std::string o;
    for (auto & s : v) o += (o.empty() ? "" : ",") + s;
    return o;
}
}  // namespace

TCASE("personal_pairs") {
    auto d = t::fresh_dir("pairs");
    t::spit(d / "select_corpus.enabled", "");
    const std::string file = (d / "recent_pairs.tsv").string();
    const int64_t T = now_sec();
    int64_t offset = 0;
    set_clock_for_test([&] { return T + offset; });
    PersonalPairs pp;

    pp.init(file);
    pp.record("今天", T - 100);
    pp.record("天气", T - 95);
    pp.record("不错", T - 60);
    CHECK(pp.eff("今天", "天气", T) > 0.99);
    CHECK(pp.eff("天气", "不错", T) == 0);
    CHECK(!pp.prev(T));
    pp.record("天气", T - 10); pp.record("真好", T - 8);
    pp.record("hello", T - 5); pp.record("world", T - 4);
    CHECK(pp.eff("hello", "world", T) == 0);
    const std::string lng = "这是一个很长很长很长的句子";
    pp.record(lng, T - 3); pp.record("好", T - 2);
    CHECK(pp.eff(lng, "好", T) == 0);
    pp.record("你好", T); pp.reset();
    CHECK(!pp.prev(T));

    pp.reset_all();
    t::spit(file, std::to_string(T - 14 * 86400) + "\t喜欢\t吃饭\n");
    pp.init(file);
    CHECK(std::fabs(pp.eff("喜欢", "吃饭", T) - std::exp(-1)) < 0.02);
    pp.record("喜欢", T - 3); pp.record("吃饭", T - 2); pp.record("喜欢", T - 1); pp.record("吃饭", T);
    CHECK(pp.eff("喜欢", "吃饭", T) > 1.3);
    pp.reset_all(); pp.init(file);
    CHECK(pp.eff("喜欢", "吃饭", T) > 1.3);

    pp.reset_all();
    std::remove((d / "recent_pairs.archive.tsv").string().c_str());
    {
        std::string s = std::to_string(T - 100 * 86400) + "\t旧\t词\n";
        for (int i = 1; i <= 6100; i++) s += std::to_string(T - 10) + "\t甲" + std::to_string(i) + "\t乙\n";
        t::spit(file, s);
    }
    pp.init(file);
    CHECK(pp.eff("旧", "词", T) == 0);
    CHECK_EQ(count_lines(file), 6000);
    CHECK(pp.eff("甲6100", "乙", T) > 0 && pp.eff("甲1", "乙", T) == 0);
    CHECK_EQ(count_lines(d / "recent_pairs.archive.tsv"), 101);

    // 纠错记忆
    pp.reset_all();
    std::remove(file.c_str());
    std::remove((d / "recent_choices.tsv").string().c_str());
    pp.init(file);
    pp.record_choice("明天", "tianqi", "天气", 2.0, T);
    CHECK(pp.choice_eff("明天", "tianqi", "天气", T) > 1.9);
    CHECK(pp.choice_eff("昨天", "tianqi", "天气", T) == 0 && pp.choice_eff("明天", "tianqi", "天机", T) == 0);
    pp.record_choice("明天", "Tianqi", "天气", 2.0, T);
    pp.record_choice("明天", "t", "天", 2.0, T);
    CHECK(pp.choice_eff("明天", "Tianqi", "天气", T) == 0);
    CHECK_EQ(count_lines(d / "recent_choices.tsv"), 1);
    pp.record_choice("明天", "tianqi", "天气", 0.5, T + 5);
    CHECK(pp.choice_eff("明天", "tianqi", "天气", T + 5) > 2.3);
    pp.reset_all(); pp.init(file);
    CHECK(pp.choice_eff("明天", "tianqi", "天气", T + 5) > 2.0);
    CHECK(std::fabs(pp.choice_eff("明天", "tianqi", "天气", T + 30 * 86400) / pp.choice_eff("明天", "tianqi", "天气", T) -
                    std::exp(-1)) < 0.05);
    // 文件里的权重写法与 Lua 的 %g 一致
    CHECK(t::slurp(d / "recent_choices.tsv").find("\t天气\t0.5\n") != std::string::npos);
    set_clock_for_test(nullptr);
}

TCASE("recent_words") {
    auto d = t::fresh_dir("recent");
    t::spit(d / "select_corpus.enabled", "");
    const int64_t T = now_sec();
    int64_t offset = 0;
    set_clock_for_test([&] { return T + offset; });
    PersonalPairs pp;
    pp.init((d / "recent_pairs.tsv").string());
    RecentConfig cfg;
    RecentWords rw;
    rw.init((d / "recent_words.tsv").string(), cfg, &pp);
    auto commit = [&](const std::string & s) { rw.on_commit({s, "phrase"}, false, false); };
    commit("明天"); commit("天气"); pp.reset(); commit("明天"); commit("天气");
    offset += 61;
    commit("天机");
    commit("天下"); commit("天下");
    auto before = run(rw, "tianqi", {"天启", "天空", "天气", "天机"});
    CHECK(before[1] == "天下" || before[1] == "天机");   // 候选里没有天下：按最近使用应是天机
    CHECK_EQ(before[1], std::string("天机"));
    commit("明天");
    auto out = run(rw, "tianqi", {"天启", "天空", "天气", "天机"});
    CHECK_EQ(out[1], std::string("天气"));
    CHECK_EQ(join(out), std::string("天启,天气,天机,天空"));

    RecentConfig cfg2 = cfg;
    cfg2.pairs = false;
    RecentWords rw2;
    rw2.init((d / "recent_words.tsv").string(), cfg2, &pp);
    rw2.on_commit({"明天", "phrase"}, false, false);
    auto out2 = run(rw2, "tianqi", {"天启", "天空", "天气", "天机"});
    CHECK_EQ(out2[1], std::string("天机"));

    // 统一排序：不改顺序，只给提示
    RecentConfig cu = cfg;
    cu.unified = true;
    RecentWords ru;
    ru.init((d / "recent_words.tsv").string(), cu, &pp);
    std::vector<Cand> buf;
    for (auto s : {"天启", "天空", "天启", "天机"}) { Cand c; c.text = s; c.type = "phrase"; buf.push_back(c); }
    buf[1].type = "completion";
    RankHints h;
    std::vector<int> order;
    CHECK(ru.filter("tianqi", buf, {}, h, order));
    CHECK_EQ(join({std::to_string(order[0]), std::to_string(order[1]), std::to_string(order[2]), std::to_string(order[3])}),
             std::string("0,1,2,3"));
    CHECK_EQ(h.ro["天启"], 1);
    CHECK_EQ(h.ro["天机"], 4);
    CHECK(h.rec.count("天机") == 1 && h.rec.count("天空") == 0);
    CHECK(!ru.filter("Tianqi", buf, {}, h, order));
    CHECK(ru.filter("tian'qi", buf, {}, h, order));

    // 归档：3500 条里挤出最旧的 500 条
    std::remove((d / "recent_words.archive.tsv").string().c_str());
    {
        std::string s;
        for (int i = 1; i <= 3500; i++) s += std::to_string(T - 3600 + i) + "\t词" + std::to_string(i) + "\n";
        t::spit(d / "recent_words.tsv", s);
    }
    RecentWords rw3;
    rw3.init((d / "recent_words.tsv").string(), cfg, &pp);
    CHECK_EQ(count_lines(d / "recent_words.tsv"), 3000);
    CHECK_EQ(count_lines(d / "recent_words.archive.tsv"), 500);
    CHECK(t::slurp(d / "recent_words.tsv").rfind(std::to_string(T - 3600 + 501) + "\t词501\n", 0) == 0);

    // 纠错记忆让所选词排到靠前位置
    pp.reset_all();
    std::remove((d / "recent_pairs.tsv").string().c_str());
    std::remove((d / "recent_words.tsv").string().c_str());
    std::remove((d / "recent_choices.tsv").string().c_str());
    pp.init((d / "recent_pairs.tsv").string());
    RecentWords rw9;
    rw9.init((d / "recent_words.tsv").string(), cfg, &pp);
    pp.record("明天", now_sec());
    pp.record_choice("明天", "tianqi", "天机", 2.0);
    CHECK_EQ(run(rw9, "tianqi", {"天启", "天空", "天气", "天机"})[1], std::string("天机"));

    // 只提升覆盖整段输入的候选：最近上屏过的“天”只占 tian，不能挤到整词“天气”前面
    rw9.on_commit({"天", "phrase"}, false, false);
    {
        std::vector<Cand> buf;
        for (auto [s, end] : std::vector<std::pair<const char *, size_t>>{{"天启", 6}, {"天空", 6}, {"天气", 6}, {"天", 4}}) {
            Cand c; c.text = s; c.type = "phrase"; c.end = end; buf.push_back(c);
        }
        RankHints h;
        std::vector<int> order;
        CHECK(rw9.filter("tianqi", buf, {}, h, order));
        CHECK_EQ(join({buf[order[0]].text, buf[order[1]].text, buf[order[2]].text, buf[order[3]].text}),
                 std::string("天启,天空,天气,天"));
    }
    set_clock_for_test(nullptr);
}

TCASE("crlf_records") {
    // Windows 上旧版本按文本模式追加，记录行是 \r\n 结尾：三份个人记录都要能读出来
    auto d = t::fresh_dir("crlf");
    const int64_t T = now_sec();
    const std::string ts = std::to_string(T - 120);
    t::spit(d / "recent_words.tsv", ts + "\t小翼\r\n");
    t::spit(d / "recent_pairs.tsv", ts + "\t昨天\t小翼\r\n");
    t::spit(d / "recent_choices.tsv", ts + "\t昨天\txiaoyi\t小翼\t2\r\n");
    PersonalPairs pp;
    pp.init((d / "recent_pairs.tsv").string());
    CHECK(pp.eff("昨天", "小翼", T) > 0.9);
    CHECK(pp.choice_eff("昨天", "xiaoyi", "小翼", T) > 1.9);
    RecentConfig cfg;
    cfg.unified = true;
    RecentWords rw;
    rw.init((d / "recent_words.tsv").string(), cfg, &pp);
    std::vector<Cand> buf(1);
    buf[0].text = "小翼";
    buf[0].type = "phrase";
    RankHints h;
    std::vector<int> o;
    rw.filter("xiaoyi", buf, {}, h, o);
    CHECK_EQ(h.rec.count("小翼"), 1u);
    // 新追加的记录不再带 \r
    rw.on_commit({"小姨", "phrase"}, false, false);
    CHECK(t::slurp(d / "recent_words.tsv").find("\t小姨\n") != std::string::npos);
    CHECK(t::slurp(d / "recent_words.tsv").find("\t小姨\r\n") == std::string::npos);
}

TCASE("undo_after_backspace") {
    // 选词后立刻退格：撤回这次上屏记的词对、纠错记忆与“最近用过”，以前的记录不受影响
    auto d = t::fresh_dir("undo");
    const int64_t T = now_sec();
    int64_t offset = 0;
    set_clock_for_test([&] { return T + offset; });
    PersonalPairs pp;
    pp.init((d / "recent_pairs.tsv").string());
    RecentConfig cfg;
    cfg.unified = true;
    RecentWords rw;
    rw.init((d / "recent_words.tsv").string(), cfg, &pp);
    auto commit = [&](const std::string & s) { rw.on_commit({s, "phrase"}, false, false); };
    auto used = [&](const std::string & w) {
        std::vector<Cand> buf(1);
        buf[0].text = w;
        buf[0].type = "phrase";
        RankHints h;
        std::vector<int> o;
        rw.filter("xiaoyi", buf, {}, h, o);
        return h.rec.count(w);
    };
    auto lines_with = [&](const char * name, const std::string & w) {
        std::vector<std::string> l;
        read_lines((d / name).string(), l);
        int n = 0;
        for (auto & x : l) n += x.find(w) != std::string::npos;
        return n;
    };

    // 以前正常用过一次“小姨”
    commit("昨天");
    pp.record_choice("昨天", "xiaoyi", "小姨", 2.0);
    commit("小姨");
    offset += 10;

    // 选错“校医”，2 秒内退格：全部撤回，文件里也删掉
    commit("昨天");
    pp.record_choice("昨天", "xiaoyi", "校医", 2.0);
    commit("校医");
    CHECK(pp.eff("昨天", "校医") > 0.9 && pp.choice_eff("昨天", "xiaoyi", "校医") > 1.9 && used("校医") == 1);
    CHECK(lines_with("recent_words.tsv", "校医") == 1 && lines_with("recent_pairs.tsv", "校医") == 1 &&
          lines_with("recent_choices.tsv", "校医") == 1);
    offset += 2;
    pp.undo_last("校医");
    rw.undo_last("校医");
    CHECK_EQ(pp.eff("昨天", "校医"), 0.0);
    CHECK_EQ(pp.choice_eff("昨天", "xiaoyi", "校医"), 0.0);
    CHECK_EQ(used("校医"), 0u);
    CHECK(lines_with("recent_words.tsv", "校医") == 0 && lines_with("recent_pairs.tsv", "校医") == 0 &&
          lines_with("recent_choices.tsv", "校医") == 0);
    CHECK(lines_with("recent_words.tsv", "小姨") == 1 && lines_with("recent_choices.tsv", "小姨") == 1);
    // 重新加载后同样没有
    {
        PersonalPairs p2;
        p2.init((d / "recent_pairs.tsv").string());
        CHECK_EQ(p2.eff("昨天", "校医"), 0.0);
        CHECK_EQ(p2.choice_eff("昨天", "xiaoyi", "校医"), 0.0);
        CHECK(p2.eff("昨天", "小姨") > 0.5);
    }

    // 已有记录的词：撤回后恢复成这次之前的值，不是清零
    offset += 10;
    commit("昨天");
    const int64_t at = T + offset + 1;
    const double e0 = pp.eff("昨天", "小姨", at), c0 = pp.choice_eff("昨天", "xiaoyi", "小姨", at);
    pp.record_choice("昨天", "xiaoyi", "小姨", 2.0);
    commit("小姨");
    CHECK(pp.eff("昨天", "小姨", at) > e0 + 0.9);
    pp.undo_last("小姨");
    rw.undo_last("小姨");
    CHECK_NEAR(pp.eff("昨天", "小姨", at), e0, 1e-9);
    CHECK_NEAR(pp.choice_eff("昨天", "xiaoyi", "小姨", at), c0, 1e-9);

    // 撤回时限可设：5 秒时 4 秒后仍撤回，默认 3 秒则不撤回
    offset += 10;
    commit("昨天");
    pp.record_choice("昨天", "xiaoyi", "笑意", 2.0);
    commit("笑意");
    offset += 4;
    rw.undo_last("笑意");
    CHECK_EQ(used("笑意"), 1u);
    rw.undo_last("笑意", 5);
    pp.undo_last("笑意", 5);
    CHECK_EQ(used("笑意"), 0u);
    CHECK_EQ(pp.choice_eff("昨天", "xiaoyi", "笑意"), 0.0);
    CHECK_EQ(used("小姨"), 1u);
    CHECK(lines_with("recent_words.tsv", "小姨") == 1 && lines_with("recent_choices.tsv", "小姨") == 1);

    // 不撤回：词不对、超过 3 秒、已经撤回过、之后又上屏了别的词
    offset += 10;
    commit("昨天");
    pp.record_choice("昨天", "xiaoyi", "小翼", 2.0);
    commit("小翼");
    pp.undo_last("小姨");
    rw.undo_last("小姨");
    CHECK(pp.eff("昨天", "小翼") > 0.9 && used("小翼") == 1);
    offset += 4;
    pp.undo_last("小翼");
    rw.undo_last("小翼");
    CHECK(pp.eff("昨天", "小翼") > 0.9 && pp.choice_eff("昨天", "xiaoyi", "小翼") > 1.9 && used("小翼") == 1);
    commit("明天");
    commit("天气");
    pp.undo_last("明天");
    rw.undo_last("明天");
    CHECK(pp.eff("明天", "天气") > 0.9 && lines_with("recent_words.tsv", "明天") == 1);
    pp.undo_last("天气");
    rw.undo_last("天气");
    pp.undo_last("天气");
    rw.undo_last("天气");
    CHECK_EQ(pp.eff("明天", "天气"), 0.0);
    CHECK(lines_with("recent_words.tsv", "明天") == 1);
    set_clock_for_test(nullptr);
}

#ifdef SUZU_REPO_ROOT
TCASE("pair_base") {
    auto d = t::fresh_dir("base_test");
    t::fs::create_directories(d / "dict");
    t::spit(d / "dict/base.dict.yaml",
            "---\nname: base\n...\n今天\tjin tian\t1\n天气\ttian qi\t1\n不错\tbu cuo\t1\n喜欢\txi huan\t1\n吃饭\tchi fan\t1\n");
    t::spit(d / "text.txt", "今天天气不错\n今天天气真好\n我喜欢吃饭\n");
    t::fs::create_directories(d / "ud");
    const std::string out = (d / "ud/personal_pairs_base.tsv").string();
    const std::string cmd = std::string("python3 -I '") + SUZU_REPO_ROOT + "/tools/import_pair_base.py' --dict '" +
                            (d / "dict").string() + "' --out '" + out + "' --text '" + (d / "text.txt").string() +
                            "' > /dev/null 2>&1";
    CHECK(std::system(cmd.c_str()) == 0);
    PersonalPairs pp;
    pp.init((d / "ud/recent_pairs.tsv").string());
    const int64_t far = now_sec() + 400 * 86400;
    CHECK_EQ(pp.eff("今天", "天气", far), 2.0);
    CHECK_EQ(pp.eff("天气", "不错", far), 1.0);
    CHECK_EQ(pp.eff("天气", "吃饭", far), 0.0);
    const int64_t t0 = now_sec();
    pp.record("今天", t0 - 10); pp.record("天气", t0 - 8);
    CHECK(pp.eff("今天", "天气", t0) > 2.9);
    // 换盐：查不到
    std::string body = t::slurp(out);
    const size_t p = body.find("#salt\t");
    size_t e = body.find('\n', p);
    body.replace(p, e - p, "#salt\t0000000000000000");
    t::spit(out, body);
    pp.reset_all();
    pp.init((d / "ud/recent_pairs.tsv").string());
    CHECK(pp.eff("今天", "天气", far) < 0.001);
}
#endif
