// suzu_engine_test refine：精排接在组合之后的端到端检查。组合用真实模型，精排模型用假的
#include "runtime/tests/fake_refiner.h"
#include "tools/engine_test_util.h"

using namespace engine_test;

int run_refine(Caller & c) {
    const char * mb = std::getenv("SUZU_TEST_MODEL_B");
    const char * vb = std::getenv("SUZU_TEST_VOCAB_B");
    if (!mb || !vb) {
        std::printf("SKIP: 未设置 SUZU_TEST_MODEL_B / SUZU_TEST_VOCAB_B\n");
        return 77;
    }
    auto log = std::make_shared<refine_test::FakeLog>();
    int loads = 0;
    c.e.set_refiner_loader([&](const std::string & path, int, std::string * err) -> std::unique_ptr<suzu::Refiner> {
        loads++;
        if (path == "missing") { *err = "no such file"; return nullptr; }
        return std::make_unique<refine_test::FakeRefiner>(log);
    });
    const std::vector<std::string> C = {"经理", "经历", "精力"};
    const auto set = [&](const std::string & refiner) {
        c.config([&](suzu::EngineConfig & cfg) {
            cfg.model_b_path = mb;
            cfg.vocab_b_path = vb;
            cfg.weight_a = 0.4;
            cfg.refiner_path = refiner;
            cfg.refine.margin = 100;   // 总是比较，结果才好预期
        });
        const double t0 = now_ms();
        while (c.e.score("他在公司当", C, 0).status != ScoreStatus::Ok && now_ms() - t0 < 60000) sleep_ms(20);
    };
    const auto score = [&](const std::string & ctx, const std::string & seen, int64_t now = 100) {
        c.e.set_seen(seen, now);
        auto r = c.e.score(ctx, C, 0);
        c.e.set_seen("", 0);
        return r;
    };
    const auto count = [&](const char * k) { return status_int(c.status(), std::string("\"") + k + "\":").value_or(-1); };

    set("");
    const auto plain = score("明天开会。他在公司当", "他在公司当");
    check("没有配置精排：不加载，给了可见文字也不影响", plain.status == ScoreStatus::Ok && loads == 0 && count("refined") == 0);
    set("missing");
    check("精排加载失败：照常按组合打分，分数逐位相同", loads == 1 && score("明天开会。他在公司当", "他在公司当").scores == plain.scores &&
                                                           c.e.fusion_status_json().find("refiner") == std::string::npos);
    set("fake");
    check("精排加载", c.e.fusion_status_json().find("\"refiner\":\"fake\"") != std::string::npos, c.e.fusion_status_json());
    check("没给可见文字：分数逐位相同，记忆不动", c.e.score("明天开会。他在公司当", C, 0).scores == plain.scores && log->memory.empty());

    log->ever.clear();   // 加载时的预热不算
    log->bonus = {{"经理", -30}, {"经历", -1}, {"精力", -30}};
    const auto a = score("明天开会。他在公司当", "他在公司当");
    const size_t best = (size_t)(std::max_element(a.scores.begin(), a.scores.end()) - a.scores.begin());
    check("精排改变首位，最高分不变", a.cands[best] == "经历" && std::fabs(*std::max_element(a.scores.begin(), a.scores.end()) -
                                      *std::max_element(plain.scores.begin(), plain.scores.end())) < 1e-9);
    check("只读可见文字，不读续接的部分", log->ever == "|他在公司当", log->ever);
    const int n = log->scored;
    check("翻页等重复请求走缓存", score("明天开会。他在公司当", "他在公司当").cache_hit && log->scored == n);

    // 打了别的字又删回来：记忆经过变化，不能沿用旧结果
    score("明天开会。他在公司当经理了", "他在公司当经理了");
    const auto back = score("明天开会。他在公司当", "他在公司当");
    check("文字变过再变回来：重新计算", !back.cache_hit && log->memory.size() == 6);

    // 可见文字与上文对不上，或后台打分：不用记忆
    const std::string ever = log->ever;
    check("可见文字不是上文的结尾：不精排", score("今天的安排已经定了", "别的输入框").status == ScoreStatus::Ok && log->ever == ever);
    c.e.set_seen("他在公司当", 100);
    c.e.score_quiet("后台的上文他在公司当", C, 0);
    c.e.set_seen("", 0);
    check("后台打分不碰记忆", log->ever == ever);

    // 预解码先读好，打分时不用再读
    c.e.set_seen("他在公司当了很久的", 101);
    c.e.prepare("他在公司当了很久的");
    c.e.set_seen("", 0);
    for (int i = 0; i < 200 && log->memory.size() != 10; i++) sleep_ms(5);
    check("预解码时读入新增的字", log->ever == ever + "了很久的", log->ever);

    // 精排中途失败：这一次用组合的分数
    const auto want = c.e.score("失败时的上文他在公司当", C, 0);
    log->fail = true;
    const auto f = score("失败时的上文他在公司当", "失败时的上文他在公司当", 102);
    check("精排失败：退回组合的分数", f.status == ScoreStatus::Ok && f.scores == want.scores && log->memory.empty());

    score("清空之前的内容", "清空之前的内容", 103);
    c.e.forget_memo();
    for (int i = 0; i < 200 && !log->memory.empty(); i++) sleep_ms(5);
    check("清空记忆", log->memory.empty());
    c.e.set_enabled(false);
    sleep_ms(200);
    c.e.set_enabled(true);
    set("fake");
    check("关闭再开启：重新加载，记忆是空的", loads == 3 && log->memory.empty(), std::to_string(loads));
    check("统计", count("refined") > 0 && c.status().find("\"refine_ms\"") != std::string::npos);
    return finish();
}
