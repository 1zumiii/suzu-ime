// 处理器：选词统计、训练语料、纠错记忆、清上文、整段上屏补全（逐条移植自原 Lua 测试 select_stats_test）
#include "test_util.h"

#include "fakes.h"
#include "logic/clock.h"
#include "logic/files.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;

namespace {
std::vector<std::string> lines_of(const t::fs::path & p) {
    std::vector<std::string> l;
    read_lines(p.string(), l);
    return l;
}
std::vector<std::string> fields(const std::string & l) {
    std::vector<std::string> r;
    size_t st = 0;
    for (;;) {
        size_t p = l.find('\t', st);
        r.push_back(l.substr(st, p == std::string::npos ? std::string::npos : p - st));
        if (p == std::string::npos) break;
        st = p + 1;
    }
    return r;
}
SelectQuery pick(const std::string & text, int idx, const std::string & input) {
    SelectQuery q;
    Cand c;
    c.text = text;
    c.type = "phrase";
    c.end = input.size();
    q.cand = c;
    q.input = input;
    q.selected_index = idx;
    return q;
}
std::shared_ptr<SelectInfo> info_of(const std::string & input, std::vector<std::pair<std::string, int>> o,
                                    std::vector<std::pair<std::string, int>> f, int n, const std::string & s1) {
    auto i = std::make_shared<SelectInfo>();
    i->input = input;
    for (auto & [k, v] : o) i->o[k] = v;
    for (auto & [k, v] : f) { i->f[k] = v; i->f_order.push_back(k); }
    i->n = n;
    i->s1 = s1;
    i->t = now_sec();
    return i;
}
}  // namespace

TCASE("select_stats") {
    auto d = t::fresh_dir("stats");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.sid = "";
    host.in = "jingli";
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    {
        SessionState st;
        RerankProcessor p(host, st, &ai);
        p.init();
        CHECK(!shared().select_stats_on);
    }
    t::spit(d / "select_stats.enabled", "");
    SessionState st;
    RerankProcessor p(host, st, &ai);
    p.init();
    CHECK(shared().select_stats_on);
    st.select_info = info_of("jingli", {{"经理", 1}, {"经历", 2}, {"精力", 3}}, {{"精力", 1}, {"经历", 2}, {"经理", 3}}, 3, "miss");
    st.select_info->mg = 1.234;
    st.select_info->mtop = 3;
    st.select_info->ft = "精力";
    st.select_info->bt = "经理";
    p.on_select(pick("精力", 0, "jingli"));
    auto ls = lines_of(d / "select_stats.tsv");
    CHECK_EQ(ls.size(), 1u);
    auto f = fields(ls.at(0));
    CHECK_EQ(f.size(), 18u);
    CHECK(f[14] == "-" && f[15] == "-");
    CHECK(f[16] == "1" && f[17] == "0");
    CHECK(f[1] == "1" && f[3] == "6" && f[4] == "3");
    CHECK(f[5] == "3" && f[6] == "1");
    CHECK(f[11] == "12" && f[12] == "0" && f[13] == "3");
    CHECK(ls[0].find("jingli") == std::string::npos);
    p.on_select(pick("精力", 0, "jingli"));
    CHECK_EQ(lines_of(d / "select_stats.tsv").size(), 1u);

    host.opts["ai_rerank"] = false;
    host.in = "hao";
    st.select_info.reset();
    p.on_select(pick("好", 2, "hao"));
    f = fields(lines_of(d / "select_stats.tsv").at(1));
    CHECK(f[1] == "0" && f[5] == "3" && f[6] == "3");

    host.opts["ai_rerank"] = true;
    host.in = "jingliguolai";
    st.select_info = info_of("jingli", {{"精力", 3}}, {{"精力", 1}}, 3, "hit");
    p.on_select(pick("精力", 1, "jingliguolai"));
    f = fields(lines_of(d / "select_stats.tsv").at(2));
    CHECK(f[4] == "0" && f[5] == "2");
    CHECK(f[16] == "-" && f[17] == "-");
    const std::string diag = t::slurp(d / "select_stats_diag.txt");
    CHECK(diag.find("init stats_on=true") != std::string::npos);
    CHECK(diag.find("select_notifier fired #1") != std::string::npos);
    CHECK(diag.find("jingli") == std::string::npos && diag.find("精力") == std::string::npos);
}

TCASE("select_corpus") {
    auto d = t::fresh_dir("corpus");
    t::spit(d / "select_corpus.enabled", "");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    auto mk = [&](double rate) {
        host.cfg.v["llm_rerank/select_anchor_rate"] = std::to_string(rate);
    };
    mk(0.0);
    host.in = "jingli";
    SessionState st;
    RerankProcessor p(host, st, &ai);
    p.init();
    auto info = info_of("jingli", {{"经理", 1}, {"精力", 3}}, {{"经理", 1}, {"精力", 2}}, 3, "hit");
    info->ft = info->of = "经理";
    st.select_info = info;
    p.on_select(pick("精力", 1, "jingli"));
    auto cl = lines_of(d / "select_corpus.tsv");
    CHECK_EQ(cl.size(), 1u);
    auto cf = fields(cl.at(0));
    CHECK_EQ(cf.size(), 11u);
    CHECK(cf[4] == "精力" && cf[5] == "经理" && cf[6] == "经理" && cf[7] == "hard");
    CHECK(std::stoll(cf[1]) % 60 == 0);
    CHECK_EQ(cf[10], std::string("0"));

    // 选首位、锚点率 0：不记
    auto i2 = info_of("jingli", {{"经理", 1}}, {{"经理", 1}}, 3, "hit");
    i2->ft = i2->of = "经理";
    st.select_info = i2;
    p.on_select(pick("经理", 0, "jingli"));
    CHECK_EQ(lines_of(d / "select_corpus.tsv").size(), 1u);

    // 锚点率 1：记为 anchor
    mk(1.0);
    SessionState st5;
    RerankProcessor p5(host, st5, &ai);
    p5.init();
    host.in = "jingli2";
    auto i5 = info_of("jingli2", {{"经理", 1}}, {{"经理", 1}}, 3, "hit");
    i5->ft = i5->of = "经理";
    st5.select_info = i5;
    p5.on_select(pick("经理", 0, "jingli2"));
    cl = lines_of(d / "select_corpus.tsv");
    CHECK(cl.size() == 2 && fields(cl[1])[7] == "anchor");
    // 英文不记
    st5.select_info.reset();
    host.in = "hello";
    p5.on_select(pick("hello", 1, "hello"));
    CHECK_EQ(lines_of(d / "select_corpus.tsv").size(), 2u);

    // 选词后立刻退格：追加 revise
    mk(0.0);
    SessionState st7;
    RerankProcessor p7(host, st7, &ai);
    p7.init();
    host.in = "jingli3";
    auto i7 = info_of("jingli3", {}, {{"精力", 2}}, 3, "hit");
    i7->ft = i7->of = "经理";
    st7.select_info = i7;
    p7.on_select(pick("精力", 1, "jingli3"));
    host.in = "";
    p7.process_key({"BackSpace", false, false, false, 0xff08});
    cl = lines_of(d / "select_corpus.tsv");
    CHECK_EQ(cl.size(), 4u);
    CHECK(cl.size() == 4 && cl[3] == "revise\t" + fields(cl[2])[0]);

    // 整段上屏：先上屏、清空组合，再通知选词
    SessionState st9;
    host.cfg.v["llm_rerank/select_anchor_rate"] = "1";
    RerankProcessor p9(host, st9, &ai);
    p9.init();
    const size_t before = lines_of(d / "select_corpus.tsv").size();
    auto i9 = info_of("jinglia", {{"经理", 1}, {"精力", 2}}, {{"经理", 1}, {"精力", 2}}, 2, "hit");
    i9->ft = i9->of = "经理";
    i9->prev = "明天";
    i9->rp = JValue::object();
    i9->has_nat = true;
    i9->nat = {{"经理", 7}};
    st9.select_info = i9;
    host.in = "";
    SelectQuery q;
    q.input = "";
    q.last_commit = CommitRecord{"精力", "phrase"};
    p9.on_select(q);
    p9.on_select(q);
    cl = lines_of(d / "select_corpus.tsv");
    CHECK_EQ(cl.size(), before + 1);
    auto cf2 = fields(cl.back());
    CHECK(cf2[4] == "精力" && cf2[7] == "hard");
    const std::string rs = t::slurp(d / "select_replay.jsonl");
    CHECK(rs.find("\"post_head\":0") != std::string::npos);
    CHECK(rs.find("\"chosen\":\"精力\"") != std::string::npos && rs.find("\"input\":\"jinglia\"") != std::string::npos);
    CHECK(t::slurp(d / "recent_choices.tsv").find("明天\tjinglia\t精力") != std::string::npos);
    auto i10 = info_of("jinglib", {}, {{"精力", 2}}, 2, "hit");
    i10->t = now_sec() - 60;
    i10->prev = "明天";
    st9.select_info = i10;
    p9.on_select(q);
    CHECK_EQ(lines_of(d / "select_corpus.tsv").size(), before + 1);
}

TCASE("ctx_reset_and_history") {
    auto d = t::fresh_dir("ctxreset");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    SessionState st;
    RerankProcessor p(host, st, &ai);
    host.on_option = [&](const std::string & n) { p.on_option(n); };
    p.init();
    shared().pairs.record("明天", now_sec());
    CHECK(shared().pairs.prev().value_or("") == "明天");
    host.opts["ai_ctx_reset"] = true;
    p.on_option("ai_ctx_reset");
    CHECK(!shared().pairs.prev());
    CHECK(!host.opts["ai_ctx_reset"]);

    // 上屏历史 → 上文；编辑键清空并拒绝按键
    host.history = {{"今天", "phrase"}, {"天气", "phrase"}};
    host.in = "h";
    p.process_key({"h", false, false, false, 'h'});
    CHECK_EQ(st.history.size(), 2u);
    CHECK(!ai.prepared.empty() && ai.prepared.back() == "今天天气");
    host.in = "";
    CHECK(p.process_key({"BackSpace", false, false, false, 0xff08}) == KeyResult::Rejected);
    CHECK(st.history.empty());
    CHECK(ai.prepared.back().empty());
    // 编辑后的旧记录永久忽略，只认之后新增的上屏
    host.history.push_back({"很好", "phrase"});
    host.in = "w";
    p.process_key({"w", false, false, false, 'w'});
    CHECK(st.history.size() == 1 && st.history[0] == "很好");
    CHECK(shared().freq.eff("很好") > 0.9);
}

TCASE("restricted_editor_learning") {
    auto d = t::fresh_dir("restricted_editor");
    t::spit(d / "select_corpus.enabled", "");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    shared().freq.clear();
    SessionState st;
    RerankProcessor p(host, st, &ai);
    host.on_option = [&](const std::string & n) { p.on_option(n); };
    p.init();
    RecentWords rw;
    rw.init((d / "recent_words.tsv").string(), {}, &shared().pairs);
    auto commit = [&](const std::string & text) {
        host.history.push_back({text, "phrase"});
        p.on_commit();
        rw.on_commit(host.history.back(), host.get_option("suzu_pairs_off"), host.get_option("suzu_recent_off"),
                     host.get_option("ai_no_log"));
    };
    auto backspace = [&] {
        p.process_key({"BackSpace", false, false, false, 0xff08});
        CHECK(!p.take_revised());
    };
    const auto snapshot = [&] {
        return std::vector<std::string>{t::slurp(d / "recent_words.tsv"), t::slurp(d / "recent_pairs.tsv"),
                                        t::slurp(d / "recent_choices.tsv"), t::slurp(d / "select_corpus.tsv")};
    };
    commit("昨天");
    p.on_select(pick("校医", 1, "xiaoyi"));
    commit("校医");
    const auto before = snapshot();
    for (const auto & file : before) CHECK(!file.empty());

    // Android startInput 先设置 ai_no_log，再通知清上文。受限框里即使同词退格也不能改写先前的记录。
    host.set_option("ai_no_log", true);
    CHECK(!shared().pairs.prev());
    host.set_option("ai_ctx_reset", true);
    backspace();
    commit("口令");
    CHECK(!shared().pairs.prev());
    p.process_key({"x", false, false, false, 'x'});
    CHECK_EQ(shared().freq.eff("口令"), 0.0);
    p.on_select(pick("校医", 1, "xiaoyi"));
    commit("校医");
    backspace();
    CHECK(snapshot() == before);

    commit("隐私");
    CHECK(!shared().pairs.prev());
    host.set_option("ai_no_log", false);
    host.set_option("ai_ctx_reset", true);
    backspace();
    CHECK(snapshot() == before);
    commit("明天");
    CHECK_EQ(lines_of(d / "recent_pairs.tsv").size(), 1u);
    p.on_select(pick("天气", 1, "tianqi"));
    commit("天气");
    CHECK_EQ(lines_of(d / "recent_words.tsv").size(), 4u);
    CHECK(shared().pairs.eff("明天", "天气") > 0.9);
    CHECK(shared().pairs.choice_eff("明天", "tianqi", "天气") > 1.9);

    // 独立开关与临时禁学互不覆盖。切回后首词没有前词，同词退格不能撤销上个输入框的选择。
    host.set_option("suzu_pairs_off", true);
    host.set_option("suzu_recent_off", true);
    host.set_option("ai_no_log", true);
    host.set_option("ai_no_log", false);
    commit("天气");
    p.process_key({"BackSpace", false, false, false, 0xff08});
    CHECK_EQ(p.take_revised().value_or(""), std::string("天气"));
    CHECK(shared().pairs.choice_eff("明天", "tianqi", "天气") > 1.9);
    commit("明天");
    commit("晴天");
    CHECK_EQ(lines_of(d / "recent_words.tsv").size(), 4u);
    CHECK_EQ(shared().pairs.eff("明天", "晴天"), 0.0);
}

TCASE("backspace_undo_personal") {
    // 选词上屏后 3 秒内退格：撤回词对与纠错记忆，并把词交给会话撤回“最近用过”；超过 3 秒不撤回
    auto d = t::fresh_dir("bsundo");
    const int64_t T = now_sec();
    int64_t offset = 0;
    set_clock_for_test([&] { return T + offset; });
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    SessionState st;
    RerankProcessor p(host, st, &ai);
    p.init();
    auto choose = [&](const std::string & w) {
        shared().pairs.record("昨天");
        host.history.push_back({"昨天", "phrase"});
        host.in = "xiaoyi";
        auto i = info_of("xiaoyi", {}, {{w, 2}}, 3, "hit");
        i->ft = i->of = "小姨";
        st.select_info = i;
        p.on_select(pick(w, 1, "xiaoyi"));
        host.history.push_back({w, "phrase"});
        p.on_commit();
        shared().pairs.record(w);   // 会话里由 RecentWords::on_commit 记词对
        host.in = "";
    };
    choose("校医");
    CHECK(shared().pairs.choice_eff("昨天", "xiaoyi", "校医") > 1.9 && shared().pairs.eff("昨天", "校医") > 0.9);
    offset += 2;
    p.process_key({"BackSpace", false, false, false, 0xff08});
    CHECK_EQ(shared().pairs.choice_eff("昨天", "xiaoyi", "校医"), 0.0);
    CHECK_EQ(shared().pairs.eff("昨天", "校医"), 0.0);
    CHECK_EQ(p.take_revised().value_or(""), std::string("校医"));
    CHECK(!p.take_revised());
    // 再按一次退格不再撤回
    p.process_key({"BackSpace", false, false, false, 0xff08});
    CHECK(!p.take_revised());

    offset += 30;
    choose("小翼");
    offset += 5;
    p.process_key({"BackSpace", false, false, false, 0xff08});
    CHECK(shared().pairs.choice_eff("昨天", "xiaoyi", "小翼") > 1.9 && shared().pairs.eff("昨天", "小翼") > 0.9);
    CHECK(!p.take_revised());
    set_clock_for_test(nullptr);
}
