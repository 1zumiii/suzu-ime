// 上文续接：眼前的上文太短时接上刚打过的文字，同一段文字不重复拼接，受限输入框不记也不用
#include "test_util.h"

#include "fakes.h"
#include "logic/context_carry.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/utf8.h"

using namespace suzu::logic;

TCASE("context_carry_text") {
    ContextCarry c;
    CHECK_EQ(c.join("今天", 100), std::string("今天"));
    c.note("明天一起去看电影", 100);
    CHECK_EQ(c.join("明天一起去看电影吧", 101), std::string("明天一起去看电影吧"));   // 还在同一段，没有可接的
    CHECK_EQ(c.join("几点", 102), std::string("明天一起去看电影。几点"));             // 发出去了，重新开始
    c.note("几点", 102);
    CHECK_EQ(c.join("几点出发", 103), std::string("明天一起去看电影。几点出发"));     // 续接部分不变
    c.note("几点出发", 103);
    CHECK_EQ(c.join("几点", 104), std::string("明天一起去看电影。几点"));             // 退格：仍是同一段
    CHECK_EQ(c.join("好的", 104), std::string("明天一起去看电影。几点出发。好的"));
    CHECK_EQ(c.join("", 104), std::string());                                          // 看不到上文时不接
    // 眼前的字够多就不接
    std::string longer;
    for (int i = 0; i < ContextCarry::kShort; i++) longer += "字";
    CHECK_EQ(c.join(longer, 104), longer);
    // 过期
    CHECK_EQ(c.join("好的", 103 + ContextCarry::kKeepSec + 1), std::string("好的"));
    // 接上来的部分有上限
    c.clear();
    for (int i = 0; i < 40; i++) c.note(utf8_char(0x4E00 + i) + utf8_char(0x5E00 + i) + utf8_char(0x6E00 + i), 200);
    CHECK_EQ(utf8_len(c.join("好的", 201)), ContextCarry::kTail + 1 + 2);   // 另有一个句号
    // 长文里窗口滑动：重叠的部分只算一次
    c.clear();
    c.note("春眠不觉晓处处闻啼鸟", 300);
    c.note("处处闻啼鸟夜来风雨声", 301);
    CHECK_EQ(c.join("好的", 302), std::string("春眠不觉晓处处闻啼鸟夜来风雨声。好的"));
}

TCASE("context_carry_session") {
    auto d = t::fresh_dir("carry");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    shared().carry.clear();
    SessionState st;
    RerankProcessor p(host, st, &ai);
    AppContext a(host, st, &ai);
    host.on_option = [&](const std::string & n) { p.on_option(n); a.on_option(n); };
    p.init();
    a.init();
    CHECK(st.carry_on);
    ai.host_ctx = "明天一起去看";
    host.ctext = "电影";
    a.on_commit();
    // 消息发出后输入框变短；上屏时预热的就是续接后的上文
    ai.host_ctx = "我";
    host.ctext = "觉得";
    a.on_commit();
    CHECK(!ai.prepared.empty() && ai.prepared.back() == "明天一起去看电影。我觉得");
    ai.host_ctx = "我觉得";
    CHECK_EQ(session_context(host, st, &ai), std::string("明天一起去看电影。我觉得"));
    CHECK_EQ(visible_context(host, st, &ai), std::string("我觉得"));
    // 另一个会话（换了输入框或应用）也能接上
    SessionState other;
    other.app_ctx = other.carry_on = true;
    ai.host_ctx = "收到";
    CHECK_EQ(session_context(host, other, &ai), std::string("明天一起去看电影。我觉得。收到"));
    // 受限输入框：不用，也不记
    host.opts["ai_no_log"] = true;
    CHECK_EQ(session_context(host, st, &ai), std::string("收到"));
    host.ctext = "密码";
    a.on_commit();
    host.opts["ai_no_log"] = false;
    CHECK_EQ(session_context(host, st, &ai), std::string("明天一起去看电影。我觉得。收到"));
    // 关掉 AI 就清掉
    host.set_option("ai_rerank", false);
    host.set_option("ai_rerank", true);
    CHECK_EQ(session_context(host, st, &ai), std::string("收到"));
    shared().carry.clear();
}
