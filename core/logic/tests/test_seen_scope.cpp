// 带记忆的精排拿到的可见文字：不含续接，受限输入框里不给，关掉 AI 时清空
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;
using namespace t;

namespace {
struct MemoBackend : FakeBackend {
    std::string now;                                   // 当前登记的可见文字
    std::vector<std::string> with_prepare;             // 每次预解码时登记的可见文字
    std::vector<std::string> ever;
    std::vector<std::pair<std::string, std::string>> scored;   // 打分时的上文、登记的可见文字
    int forgets = 0;
    bool memo = true;
    bool has_memo() const override { return memo; }
    void set_seen(const std::string & s, int64_t) override { now = s; if (!s.empty()) ever.push_back(s); }
    void forget_memo() override { forgets++; }
    ScoreOutcome score(const std::string & c, const std::vector<std::string> & w, bool s) override {
        scored.emplace_back(c, now);
        return FakeBackend::score(c, w, s);
    }
    bool prepare(const std::string & c) override { with_prepare.push_back(now); return FakeBackend::prepare(c); }
};
}  // namespace

TCASE("seen_scope") {
    auto d = fresh_dir("seen_scope");
    FakeHost host;
    MemoBackend ai;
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
    ai.host_ctx = "明天一起去看";
    host.ctext = "电影";
    a.on_commit();
    CHECK_EQ(ai.with_prepare.back(), std::string("明天一起去看电影"));
    CHECK(ai.now.empty());   // 用完就撤
    // 续接只给组合模型；记忆拿到的是眼前真正的文字
    ai.host_ctx = "我";
    host.ctext = "觉得";
    a.on_commit();
    CHECK_EQ(ai.prepared.back(), std::string("明天一起去看电影。我觉得"));
    CHECK_EQ(ai.with_prepare.back(), std::string("我觉得"));
    // 受限输入框：照常预解码，但不登记
    host.opts["ai_no_log"] = true;
    ai.host_ctx = "账号后面是";
    host.ctext = "密码";
    a.on_commit();
    CHECK_EQ(ai.prepared.back(), std::string("账号后面是密码"));
    CHECK(ai.with_prepare.back().empty());
    { const SeenScope s(host, st, &ai, ""); CHECK(ai.now.empty()); }
    for (const auto & s : ai.ever) CHECK(s.find("密码") == std::string::npos && s.find("账号") == std::string::npos);
    host.opts["ai_no_log"] = false;
    const int before = ai.forgets;
    host.set_option("ai_rerank", false);
    CHECK_EQ(ai.forgets, before + 1);
    host.set_option("ai_rerank", true);
    // 没有配置精排时不登记
    ai.memo = false;
    const size_t n = ai.ever.size();
    ai.host_ctx = "今天晚上吃";
    host.ctext = "什么";
    a.on_commit();
    CHECK_EQ(ai.ever.size(), n);
    shared().carry.clear();
}

// 主排序：打分时登记的是上文结尾那段真正看得见的文字，包含已选定、未上屏的字
TCASE("seen_scope_ranking") {
    auto d = fresh_dir("seen_scope_ranking");
    FakeHost host;
    MemoBackend ai;
    ai.score_of = [](const std::string &) -> std::optional<double> { return -3.0; };
    host.ud = d.string();
    host.cfg.v["translator/dictionary"] = "suzu";
    host.opts["ai_rerank"] = true;
    host.in = "huangse";
    RerankProcessor::reset_globals();
    shared().pairs.reset_all();
    shared().carry.clear();
    shared().carry.note("明天一起去看电影", 1);
    SessionState st;
    st.app_ctx = true;
    ai.host_ctx = "他喜欢";
    host.confirmed = "那种";
    RerankFilter filter(host, st, &ai);
    const auto rank = [&] {
        shared().filter_cache.reset();
        shared().cand_cap.reset();
        const char * words[] = {"黄色", "黄涩"};
        int i = 0;
        filter.begin([&]() -> std::optional<Cand> {
            if (i >= 2) return std::nullopt;
            Cand c;
            c.src = i;
            c.type = "phrase";
            c.end = host.in.size();
            c.text = words[i++];
            c.comment = "huang se";
            return c;
        });
    };
    rank();
    CHECK(!ai.scored.empty());
    CHECK_EQ(ai.scored.front().second, std::string("他喜欢那种"));
    CHECK_EQ(ai.scored.front().first, std::string("他喜欢那种"));
    CHECK(ai.now.empty());
    ai.scored.clear();
    host.opts["ai_no_log"] = true;
    rank();
    CHECK(!ai.scored.empty());
    for (const auto & s : ai.scored) CHECK(s.second.empty());
    shared().carry.clear();
}
