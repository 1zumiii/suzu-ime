// 上文清空的诊断字段（ime-230）：cut(click) 事件记清空前的历史字数等，连续清空时第二次是空操作
#include "test_util.h"

#include <sstream>
#include <vector>

#include "fakes.h"
#include "logic/files.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;

TCASE("reset_diag") {
    auto d = t::fresh_dir("resetdiag");
    t::FakeBackend ai;
    t::FakeHost host;
    host.ud = d.string();
    host.opts["ai_rerank"] = true;
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    t::spit(d / "input_log.enabled", "");
    SessionState st;
    RerankProcessor p(host, st, &ai);
    host.on_option = [&](const std::string & n) { p.on_option(n); };
    p.init();
    st.history = {"今天", "天气"};
    st.hist_trust = CtxTrust::Valid;
    host.set_option("ai_ctx_reset", true);
    host.set_option("ai_ctx_reset", true);   // 紧接着再清一次：已经空了
    std::vector<std::string> cuts;   // 每个 cut(click) 事件一行
    std::istringstream in(t::slurp(d / "input_log.jsonl"));
    for (std::string line; std::getline(in, line);)
        if (line.find("\"why\":\"click\"") != std::string::npos) cuts.push_back(line);
    CHECK_EQ(cuts.size(), static_cast<size_t>(2));
    if (cuts.size() < 2) return;
    const std::string & a = cuts[0], & b = cuts[1];
    CHECK(a.find("\"hl\":4") != std::string::npos);
    CHECK(a.find("\"tr\":1") != std::string::npos);
    CHECK(b.find("\"hl\":0") != std::string::npos);
    CHECK(b.find("\"tr\":0") != std::string::npos || b.find("\"tr\":3") != std::string::npos);
    CHECK(b.find("\"fc\":0") != std::string::npos);
    CHECK(b.find("\"pp\":0") != std::string::npos);
}
