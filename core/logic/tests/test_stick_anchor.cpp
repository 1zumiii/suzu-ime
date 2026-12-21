// 前缀稳定性只沿用模型参与选出的首选：关 AI 时按词库名次走，模型偶尔超时不丢掉它选的开头。
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_filter.h"

using namespace suzu::logic;

namespace {

struct Typing {
    t::FakeHost host;
    t::FakeBackend ai;
    SessionState st;
    RerankFilter filter{host, st, &ai};

    Typing(const std::string & sid, bool on) {
        host.ud = "/nonexistent/suzu-stick-anchor";
        host.sid = sid;
        host.cfg.v["llm_rerank/generate"] = "false";
        host.cfg.v["llm_rerank/lattice_beam"] = "0";
        host.cfg.v["llm_rerank/typo"] = "false";
        host.opts["ai_rerank"] = on;
        st.history = {"昨天就让他们把"};
        shared().filter_cache.reset();
        shared().cand_cap.reset();
    }
    std::string key(const std::string & input, const std::vector<std::string> & words) {
        host.in = input;
        size_t i = 0;
        const auto out = filter.begin([&]() -> std::optional<Cand> {
            if (i >= words.size()) return std::nullopt;
            Cand c;
            c.src = static_cast<int>(i);
            c.type = "sentence";
            c.end = input.size();
            c.text = words[i++];
            return c;
        });
        return out.empty() ? "" : out[0].text;
    }
};

const std::vector<std::string> kHalf = {"诈骗清理", "诈骗请立"}, kWhole = {"诈骗请立即", "诈骗清理基"};

}  // namespace

TCASE("stick_ignored_without_model") {
    Typing t("stick_off", false);
    CHECK_EQ(t.key("zhapianqingli", kHalf), "诈骗清理");
    CHECK_EQ(t.key("zhapianqingliji", kWhole), "诈骗请立即");   // 编码打全后，名次更好的整句不该被旧首选压住
}

TCASE("stick_kept_with_model") {
    Typing t("stick_on", true);
    t.ai.score_of = [](const std::string & w) -> std::optional<double> { return w == "诈骗请立即" ? -4.5 : -5.0; };
    CHECK_EQ(t.key("zhapianqingli", kHalf), "诈骗清理");
    CHECK_EQ(t.key("zhapianqingliji", kWhole), "诈骗清理基");   // 模型分只高 0.5，不足以改掉已显示的开头
}

TCASE("stick_survives_model_timeout") {
    Typing t("stick_timeout", true);
    t.ai.score_of = [](const std::string & w) -> std::optional<double> { return w == "诈骗清理" ? -2.0 : -9.0; };
    CHECK_EQ(t.key("zhapianqingli", {"诈骗请立", "诈骗清理"}), "诈骗清理");   // 模型选的
    t.ai.fail_why = "timeout";
    CHECK_EQ(t.key("zhapianqingliji", kWhole), "诈骗清理基");
    CHECK_EQ(t.key("zhapianqinglijij", {"诈骗请立即举", "诈骗清理基句"}), "诈骗清理基句");   // 连续超时也不丢
}
