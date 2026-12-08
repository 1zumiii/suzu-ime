// 设置程序选中的模型（suzu_active_model.json）：方案没指定模型时下发它；切换后重新下发；文件不全时退回 suzu.gguf
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;
namespace fs = std::filesystem;

namespace {

struct RecordingBackend : t::FakeBackend {
    std::vector<BackendConfig> applied;
    void apply_config(const BackendConfig & c) override { applied.push_back(c); }
};

std::string json_path(const fs::path & p) {
    std::string s = p.string(), o;
    for (char c : s) {
        if (c == '\\' || c == '"') o.push_back('\\');
        o.push_back(c);
    }
    return o;
}

void write_active(const fs::path & ud, const fs::path & model, const fs::path & vocab) {
    t::spit(ud / "suzu_active_model.json",
            "{\"active_id\":\"X\",\"model_path\":\"" + json_path(model) + "\",\"vocab_path\":\"" + json_path(vocab) +
                "\",\"top_gate\":\"1.5\"}\n");
}

void run_init(t::FakeHost & host, RecordingBackend & ai) {
    SessionState st;
    RerankProcessor p(host, st, &ai);
    p.init();
}

}  // namespace

TCASE("active_model") {
    auto root = t::fresh_dir("active_model");
    const fs::path ud = root / "rime", models = root / "my models";
    fs::create_directories(ud);
    fs::create_directories(models);
    t::spit(models / "a.gguf", "A");
    t::spit(models / "a.vocab.txt", "a");
    t::spit(models / "b.gguf", "B");
    t::spit(models / "b.vocab.txt", "b");

    t::FakeHost host;
    host.ud = ud.string();
    host.opts["ai_rerank"] = true;
    RecordingBackend ai;
    RerankProcessor::reset_globals();

    // 选中的模型在用户目录外，路径带空格
    write_active(ud, models / "a.gguf", models / "a.vocab.txt");
    run_init(host, ai);
    CHECK(ai.applied.size() == 1);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (models / "a.gguf").string());
    CHECK_EQ(ai.applied.back().vocab_path.value_or(""), (models / "a.vocab.txt").string());

    // 没切换：新会话不重复下发
    run_init(host, ai);
    CHECK(ai.applied.size() == 1);

    // 切换模型：下一个会话重新下发
    write_active(ud, models / "b.gguf", models / "b.vocab.txt");
    run_init(host, ai);
    CHECK(ai.applied.size() == 2);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (models / "b.gguf").string());

    // 选中的模型文件被删：退回用户目录的 suzu.gguf
    fs::remove(models / "b.gguf");
    run_init(host, ai);
    CHECK(ai.applied.size() == 3);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), ud.string() + "/suzu.gguf");

    // 方案指定了模型时以方案为准
    write_active(ud, models / "a.gguf", models / "a.vocab.txt");
    host.cfg.v["llm_rerank/student_model"] = (models / "b.vocab.txt").string();
    host.cfg.v["llm_rerank/student_vocab"] = (models / "b.vocab.txt").string();
    RerankProcessor::reset_globals();
    run_init(host, ai);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (models / "b.vocab.txt").string());
}
