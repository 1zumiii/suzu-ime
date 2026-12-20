// 分段选词：已选定、未上屏的文字要进后续候选的上文，排序与预解码用同一份
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;

TCASE("confirmed_ctx") {
    auto d = t::fresh_dir("confirmed");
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
    RerankFilter f(host, st, &ai);
    ai.host_ctx = "我最近在研究";

    // 没有分段：与原来相同
    CHECK_EQ(f.context_text(), std::string("我最近在研究"));
    // 选了第一段：后面的候选看得到它
    host.confirmed = "如何优化";
    CHECK_EQ(f.context_text(), std::string("我最近在研究如何优化"));
    // 连选三段：接上全部已选的段，不只最近一段
    host.confirmed = "如何优化推理";
    CHECK_EQ(f.context_text(), std::string("我最近在研究如何优化推理"));
    // 退格撤销分段选择：上文跟着退回
    host.confirmed = "如何优化";
    CHECK_EQ(f.context_text(), std::string("我最近在研究如何优化"));
    host.confirmed = "";
    CHECK_EQ(f.context_text(), std::string("我最近在研究"));
    // 读不到宿主上文时退回上屏历史，同样接上已选的段
    ai.host_ctx.reset();
    st.history = {"今天", "天气"};
    host.confirmed = "很好";
    CHECK_EQ(f.context_text(), std::string("今天天气很好"));
    // 上屏以后组合清空：上屏历史里已经有这段，不再重复接
    st.history = {"今天", "天气", "很好"};
    host.confirmed = "";
    CHECK_EQ(f.context_text(), std::string("今天天气很好"));

    // 预解码与排序用同一份上文
    ai.host_ctx = "我最近在研究";
    host.confirmed = "如何优化";
    host.in = "tuili";
    a.process_key({"t", false, false, false, 't'});
    CHECK(!ai.prepared.empty() && ai.prepared.back() == f.context_text());
    // 上屏通知里组合还在：按上屏文字算，不重复接已选的段
    host.ctext = "如何优化推理引擎";
    a.on_commit();
    CHECK_EQ(ai.prepared.back(), std::string("我最近在研究如何优化推理引擎"));
}
