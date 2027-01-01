// 设置程序选中的模型（suzu_active_model.json）：方案没指定模型时下发它；切换后重新下发；文件不全时退回 suzu.gguf
#include "test_util.h"

#include "fakes.h"
#include "logic/rerank_processor.h"
#include "logic/shared.h"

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

// 下载更新过的中文词库在用户目录，英文词典仍用随包的那份
TCASE("english_dir_with_downloaded_pack") {
    auto root = t::fresh_dir("english_dir");
    const fs::path ud = root / "rime", sd = root / "share";
    for (const auto & d : {ud / "cn_dicts_new", sd / "cn_dicts", sd / "en_dicts"}) fs::create_directories(d);
    t::spit(ud / "cn_dicts_new" / "base.dict.yaml", "");
    t::spit(sd / "cn_dicts" / "base.dict.yaml", "");
    t::spit(sd / "en_dicts" / "en.dict.yaml", "");

    t::FakeHost host;
    host.ud = ud.string();
    host.sd = sd.string();
    host.opts["ai_rerank"] = true;
    host.cfg.v["llm_rerank/lexicon_dir"] = "cn_dicts_new";
    RecordingBackend ai;
    RerankProcessor::reset_globals();
    run_init(host, ai);
    CHECK(ai.applied.size() == 1);
    CHECK_EQ(ai.applied.back().lexicon.value_or(""), ud.string() + "/cn_dicts_new");
    CHECK_EQ(ai.applied.back().english_dir.value_or(""), sd.string() + "/en_dicts");
}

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

// 组合推理（suzu_pleroma.yaml）：开启时模型 A 取代选中的模型并带上模型 B 与权重；只改权重时下一次按键就重新下发；
// 关闭或文件不全时清掉模型 B，与原来的单模型相同
TCASE("pleroma_config") {
    auto root = t::fresh_dir("pleroma_config");
    const fs::path ud = root / "rime", lib = root / "lib";
    fs::create_directories(ud);
    fs::create_directories(lib);
    for (const char * f : {"a.gguf", "a.vocab.txt", "b.gguf", "b.vocab.txt", "x.gguf", "x.vocab.txt"}) t::spit(lib / f, "x");
    write_active(ud, lib / "x.gguf", lib / "x.vocab.txt");

    t::FakeHost host;
    host.ud = ud.string();
    host.opts["ai_rerank"] = true;
    RecordingBackend ai;
    RerankProcessor::reset_globals();
    shared().overrides.reset();

    auto write_pl = [&](bool on, double w) {
        char wb[32];
        std::snprintf(wb, sizeof wb, "%.4f", w);
        t::spit(ud / "suzu_pleroma.yaml",
                std::string("patch:\n") + "  \"pleroma/enabled\": " + (on ? "true" : "false") + "\n" +
                    "  \"pleroma/model_a\": \"" + (lib / "a.gguf").string() + "\"\n" +
                    "  \"pleroma/vocab_a\": \"" + (lib / "a.vocab.txt").string() + "\"\n" +
                    "  \"pleroma/model_b\": \"" + (lib / "b.gguf").string() + "\"\n" +
                    "  \"pleroma/vocab_b\": \"" + (lib / "b.vocab.txt").string() + "\"\n" +
                    "  \"pleroma/weight_a\": " + wb + "\n  \"pleroma/schedule\": 1\n" +
                    "  \"llm_rerank/unified/top_gate\": 9\n");   // 不是 pleroma/ 的键不收
        RuntimeOverrides::notify_changed();
    };

    SessionState st;
    RerankProcessor p(host, st, &ai);
    // 没有组合文件：与原来相同，模型 B 清空
    p.init();
    CHECK(ai.applied.size() == 1);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "x.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());
    CHECK(shared().overrides.snapshot().values.count("llm_rerank/unified/top_gate") == 0);

    // 开启：下一次按键就下发组合
    write_pl(true, 0.55);
    p.process_key({"a"});
    CHECK(ai.applied.size() == 2);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "a.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or(""), (lib / "b.gguf").string());
    CHECK_EQ(ai.applied.back().vocab_b_path.value_or(""), (lib / "b.vocab.txt").string());
    CHECK_NEAR(ai.applied.back().weight_a.value_or(-1), 0.55, 1e-9);
    CHECK_EQ(ai.applied.back().fusion_schedule.value_or(-1), 1);

    // 没变：不重复下发
    p.process_key({"b"});
    CHECK(ai.applied.size() == 2);

    // 只改权重
    write_pl(true, 0.2);
    p.process_key({"c"});
    CHECK(ai.applied.size() == 3);
    CHECK_NEAR(ai.applied.back().weight_a.value_or(-1), 0.2, 1e-9);

    // 精排模型：文件在才下发，去掉就撤回
    CHECK_EQ(ai.applied.back().refiner_path.value_or("?"), std::string());
    {
        const std::string y = t::slurp(ud / "suzu_pleroma.yaml");
        const size_t n = ai.applied.size();
        t::spit(ud / "suzu_pleroma.yaml", y + "  \"pleroma/refiner\": \"" + (lib / "r.bin").string() + "\"\n");
        RuntimeOverrides::notify_changed();
        p.process_key({"r"});
        CHECK_EQ(ai.applied.size(), n);   // 文件不存在：与没写一样
        t::spit(lib / "r.bin", "x");
        RuntimeOverrides::notify_changed();
        p.process_key({"r"});
        CHECK_EQ(ai.applied.back().refiner_path.value_or("?"), (lib / "r.bin").string());
        CHECK_EQ(ai.applied.back().model_b_path.value_or(""), (lib / "b.gguf").string());
        // 精排占比：没写时不下发，由核心用默认值；改了就重新下发
        CHECK(!ai.applied.back().refine_weight);
        // 没写但名录里有：按名录给。选择里写了的优先
        set_pleroma_refine_default([](const std::string &, const std::string &) { return std::optional<double>(0.25); });
        p.process_key({"r"});
        CHECK_NEAR(ai.applied.back().refine_weight.value_or(-1), 0.25, 1e-9);
        t::spit(ud / "suzu_pleroma.yaml", y + "  \"pleroma/refiner\": \"" + (lib / "r.bin").string() + "\"\n  \"pleroma/refine_weight\": 0.3\n");
        RuntimeOverrides::notify_changed();
        p.process_key({"r"});
        CHECK_NEAR(ai.applied.back().refine_weight.value_or(-1), 0.3, 1e-9);
        set_pleroma_refine_default(nullptr);
        t::spit(ud / "suzu_pleroma.yaml", y);
        RuntimeOverrides::notify_changed();
        p.process_key({"r"});
        CHECK_EQ(ai.applied.back().refiner_path.value_or("?"), std::string());
        ai.applied.resize(n);
    }

    // 单独使用模型库里的一个模型：只有模型 A，没有模型 B
    {
        std::string y = t::slurp(ud / "suzu_pleroma.yaml");
        y += "  \"pleroma/mode\": single\n  \"pleroma/model_s\": \"" + (lib / "b.gguf").string() + "\"\n" +
             "  \"pleroma/vocab_s\": \"" + (lib / "b.vocab.txt").string() + "\"\n";
        t::spit(ud / "suzu_pleroma.yaml", y);
        RuntimeOverrides::notify_changed();
        p.process_key({"s"});
        CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "b.gguf").string());
        CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());
        CHECK_NEAR(ai.applied.back().weight_a.value_or(-1), 1.0, 1e-9);
    }

    // 模型 B 的文件没了：退回选中的单个模型
    fs::remove(lib / "b.gguf");
    write_pl(true, 0.3);
    p.process_key({"d"});
    CHECK(ai.applied.size() == 5);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "x.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());

    // 关闭
    t::spit(lib / "b.gguf", "x");
    write_pl(false, 0.3);
    p.process_key({"e"});
    CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "x.gguf").string());
    shared().overrides.reset();
}

// 装了加载前检查（输入法进程里是 pleroma::load_ready）时按它决定：文件都在但检查不过（词表损坏、模型只写了一半）
// 就退回选中的单个模型；检查通过后，下一次组合设置变化时下发组合
TCASE("pleroma_load_check") {
    auto root = t::fresh_dir("pleroma_load_check");
    const fs::path ud = root / "rime", lib = root / "lib";
    fs::create_directories(ud);
    fs::create_directories(lib);
    for (const char * f : {"a.gguf", "a.vocab.txt", "b.gguf", "b.vocab.txt", "x.gguf", "x.vocab.txt"}) t::spit(lib / f, "x");
    write_active(ud, lib / "x.gguf", lib / "x.vocab.txt");

    t::FakeHost host;
    host.ud = ud.string();
    host.opts["ai_rerank"] = true;
    RecordingBackend ai;
    RerankProcessor::reset_globals();
    shared().overrides.reset();

    bool ready = false;
    std::string asked;
    set_pleroma_check([&](const std::string & d, const RuntimeOverrides::Snapshot & snapshot) {
        asked = d;
        CHECK_EQ(snapshot.values.at("pleroma/vocab_a"), (lib / "a.vocab.txt").string());
        CHECK_EQ(snapshot.values.at("pleroma/vocab_b"), (lib / "b.vocab.txt").string());
        return ready;
    });
    auto write_pl = [&](double w) {
        char wb[32];
        std::snprintf(wb, sizeof wb, "%.4f", w);
        t::spit(ud / "suzu_pleroma.yaml",
                std::string("patch:\n  \"pleroma/enabled\": true\n") + "  \"pleroma/model_a\": \"" + (lib / "a.gguf").string() +
                    "\"\n  \"pleroma/vocab_a\": \"" + (lib / "a.vocab.txt").string() + "\"\n  \"pleroma/model_b\": \"" +
                    (lib / "b.gguf").string() + "\"\n  \"pleroma/vocab_b\": \"" + (lib / "b.vocab.txt").string() +
                    "\"\n  \"pleroma/weight_a\": " + wb + "\n");
        RuntimeOverrides::notify_changed();
    };

    write_pl(0.5);
    SessionState st;
    RerankProcessor p(host, st, &ai);
    p.init();
    // 检查不过：文件虽然都在，也不加载组合
    CHECK(ai.applied.size() == 1);
    CHECK_EQ(asked, ud.string());
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "x.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());

    // 检查通过（例如换回了正确的词表），组合设置再变时下发组合
    ready = true;
    write_pl(0.6);
    p.process_key({"a"});
    CHECK(ai.applied.size() == 2);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "a.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or(""), (lib / "b.gguf").string());

    // 又不过：退回单个模型
    ready = false;
    write_pl(0.7);
    p.process_key({"b"});
    CHECK(ai.applied.size() == 3);
    CHECK_EQ(ai.applied.back().model_path.value_or(""), (lib / "x.gguf").string());
    CHECK_EQ(ai.applied.back().model_b_path.value_or("?"), std::string());

    set_pleroma_check(nullptr);
    shared().overrides.reset();
}
