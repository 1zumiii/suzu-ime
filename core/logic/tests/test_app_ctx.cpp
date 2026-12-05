// 上文接入层（ai_rerank_app_ctx）：宿主上文优先、净化后不足 2 个汉字退回上屏历史、点击清上文、英文模式只作废快照
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;

TCASE("app_ctx") {
    auto d = t::fresh_dir("appctx");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    SessionState st;
    RerankProcessor p(host, st, &ai);
    AppContext a(host, st, &ai);
    host.on_option = [&](const std::string & n) { p.on_option(n); a.on_option(n); };
    p.init();
    a.init();
    st.history = {"今天", "天气"};
    CHECK_EQ(session_context(host, st, &ai), std::string("今天天气"));
    ai.host_ctx = "路径 /usr/bin 之后我们一起";
    CHECK_EQ(session_context(host, st, &ai), std::string("之后我们一起"));
    ai.host_ctx = "abc 好";   // 不足 2 个汉字：退回上屏历史
    CHECK_EQ(session_context(host, st, &ai), std::string("今天天气"));
    ai.host_ctx = "我说 今天";
    CHECK_EQ(session_context(host, st, &ai, "很好"), std::string("我说今天很好"));

    // 点击：清上文与个人词对的前一个词，并让快照失效
    ai.clicked = true;
    a.process_key({"x", false, false, false, 'x'});
    CHECK(st.history.empty());
    CHECK(ai.resets == 1);
    CHECK(!host.opts["ai_ctx_reset"]);
    // 编辑键（没有未上屏编码）：快照失效
    host.in = "";
    a.process_key({"Left", false, false, false, 0xff51});
    CHECK(ai.resets == 2);
    // 英文模式：只作废快照，不预解码
    host.opts["ascii_mode"] = true;
    const size_t np = ai.prepared.size();
    a.process_key({"a", false, false, false, 'a'});
    CHECK(ai.invalidates == 1 && ai.prepared.size() == np);
    host.opts["ascii_mode"] = false;
    // 上屏：按“光标前文 + 刚上屏的字”预解码，再刷新快照
    host.ctext = "很好";
    a.on_commit();
    CHECK(!ai.prepared.empty() && ai.prepared.back() == "我说今天很好");
    CHECK(ai.kicks == 1);
    // 同一上文 30 秒内不重复预解码
    const size_t n2 = ai.prepared.size();
    a.process_key({"h", false, false, false, 'h'});
    a.process_key({"h", false, false, false, 'h'});
    CHECK_EQ(ai.prepared.size(), n2 + 1);
}
