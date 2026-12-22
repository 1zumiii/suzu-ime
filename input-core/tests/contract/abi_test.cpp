// 经 suzu_core.h 跑同一份场景，关闭 AI。环境变量 SUZU_ENGINE 选引擎：rime（默认，Rime 会话与原生管线）或 hollow（新引擎）。
// 标了 known 的是旧引擎的偏差，它必须仍然失败：哪天做到了，测试会提醒去掉标记；新引擎必须全过。只写参数给出的临时目录。
#include "contract/contract.h"

#include "suzu_core.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

namespace fs = std::filesystem;
using namespace suzu::contract;

namespace {

constexpr const char * kDict = "contract";

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

void write_shared(const fs::path & dir, const std::vector<Word> & words) {
    write_text(dir / "default.yaml", "config_version: '1.0'\nschema_list:\n  - schema: contract\nmenu:\n  page_size: 5\n");
    std::string dict = "---\nname: contract\nversion: \"1.0\"\nsort: by_weight\n...\n", tools;
    for (const auto & w : words) {
        if (!w.tool) { dict += w.text + "\t" + w.code + "\t" + std::to_string(w.weight) + "\n"; continue; }
        std::string key;
        for (char c : w.code) if (c != ' ') key.push_back(c);
        tools += "  date: " + key + "\n";
    }
    write_text(dir / "contract.dict.yaml", dict);
    write_text(dir / "contract.schema.yaml", R"(schema:
  schema_id: contract
  name: contract
  version: "1.0"
switches:
  - name: ascii_mode
    reset: 0
menu:
  page_size: 5
engine:
  processors: [ascii_composer, speller, selector, navigator, express_editor]
  segmentors: [ascii_segmentor, abc_segmentor, fallback_segmentor]
  translators: ["suzu_native_translator@date_translator", script_translator]
navigator:
  bindings:
    Left: left_by_char_no_loop
    Right: right_by_char_no_loop
    Shift+Left: left_by_syllable
    Shift+Right: right_by_syllable
ascii_composer:
  switch_key:
    Shift_L: commit_code
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
  delimiter: " '"
translator:
  dictionary: contract
  enable_user_dict: true
  enable_sentence: true
llm_rerank:
  enabled: false
date_translator:
)" + tools);
}

class AbiEngine final : public Engine {
public:
    AbiEngine(fs::path shared, fs::path user) : shared_(std::move(shared)), user_(std::move(user)) { open(); }
    ~AbiEngine() override { close(); }

    View press(int s, int key, int mods) override {
        const SuzuSnapshot * snap = nullptr;
        suzu_session_process_key(at(s), key, mods, &snap);
        return take(snap);
    }
    View select(int s, uint64_t token, int index) override { return on_page(s, SUZU_CMD_SELECT, token, index); }
    View forget(int s, uint64_t token, int index) override { return on_page(s, SUZU_CMD_FORGET, token, index); }
    View blur(int s) override {
        const SuzuSnapshot * snap = nullptr;
        suzu_session_deactivate(at(s), &snap);
        return take(snap);
    }
    View peek(int s) override {
        const SuzuSnapshot * snap = nullptr;
        suzu_session_snapshot(at(s), &snap);
        return take(snap);
    }
    void receipt(int s, uint64_t id, bool ok) override { suzu_session_commit_result(at(s), id, ok); }
    // 没有模型就没有真正迟到的结果，这里只核对没有登记过的刷新令牌会被拒绝
    View late_result(int s, const std::string &, const std::string &) override { return command(s, SUZU_CMD_REFRESH, 1); }

    // 以 Rime 导出的词典快照为准，避免依赖候选顺序
    int learned(const std::string & text) override {
        suzu_core_sync_user_data(core_);
        settle();
        int n = 0;
        std::error_code ec;
        for (const auto & d : fs::directory_iterator(user_ / "sync", ec)) {
            std::ifstream f(d.path() / (std::string(kDict) + ".userdb.txt"), std::ios::binary);
            for (std::string line; std::getline(f, line);) {
                const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find("\tc=", a + 1);
                if (b == std::string::npos || line.substr(a + 1, b - a - 1) != text) continue;
                n += std::max(0, std::atoi(line.c_str() + b + 3));
            }
        }
        return n;
    }
    bool restore(const std::string & text, const std::string & code) override {
        char * out = nullptr;
        const SuzuStatus st = suzu_core_deleted_word_restore_json(core_, kDict, code.c_str(), text.c_str(), &out);
        suzu_string_free(out);
        return st == SUZU_OK;
    }
    void restart() override { close(); open(); }
    bool ok() const { return core_ != nullptr; }

private:
    void settle() {
        for (int i = 0; i < 1000 && (suzu_core_is_maintaining(core_) || suzu_core_deploy_state(core_) == SUZU_DEPLOY_RUNNING); i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // 部署完成后引擎还要在后台准备一下
    bool ready() {
        SuzuSession * s = nullptr;
        bool on = false;
        const bool ok = suzu_session_create(core_, &s) == SUZU_OK && suzu_session_get_option(s, "ascii_mode", &on) == SUZU_OK;
        suzu_session_destroy(s);
        return ok;
    }
    void open() {
        const std::string sd = shared_.u8string(), ud = user_.u8string(), ld = (user_ / "logs").u8string();
        SuzuCoreConfig cfg;
        SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
        cfg.shared_data_dir = sd.c_str();
        cfg.user_data_dir = ud.c_str();
        cfg.log_dir = ld.c_str();
        cfg.app_name = "rime.suzu.test.contract";
        if (suzu_core_create(&cfg, &core_) != SUZU_OK) { core_ = nullptr; return; }
        settle();
        for (int i = 0; i < 1000 && !ready(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        suzu_core_ai_set_enabled(core_, false);
    }
    void close() {
        for (auto & kv : sessions_) suzu_session_destroy(kv.second);
        sessions_.clear();
        suzu_core_destroy(core_);
        core_ = nullptr;
    }
    SuzuSession * at(int s) {
        SuzuSession *& p = sessions_[s];
        if (!p && suzu_session_create(core_, &p) == SUZU_OK) {
            SuzuHostInfo host;
            SUZU_STRUCT_INIT(SuzuHostInfo, host);
            const SuzuSnapshot * snap = nullptr;
            suzu_session_activate(p, &host, &snap);
            suzu_snapshot_release(snap);
        }
        return p;
    }
    View command(int s, int cmd, int arg) {
        const SuzuSnapshot * snap = nullptr;
        suzu_session_command(at(s), cmd, arg, &snap);
        return take(snap);
    }
    View on_page(int s, int cmd, uint64_t token, int index) {
        const SuzuSnapshot * snap = nullptr;
        suzu_session_page_command(at(s), cmd, token, index, &snap);
        return take(snap);
    }
    static View take(const SuzuSnapshot * snap) {
        View v;
        if (!snap) return v;
        v.handled = snap->handled;
        if (snap->commit_text) v.commit = snap->commit_text;
        v.composition = snap->preedit;
        v.page_token = snap->page_token;
        v.commit_id = snap->commit_id;
        for (uint32_t i = 0; i < snap->candidate_count; i++) v.cands.push_back(snap->candidates[i].text);
        suzu_snapshot_release(snap);
        return v;
    }

    fs::path shared_, user_;
    SuzuCore * core_ = nullptr;
    std::map<int, SuzuSession *> sessions_;
};

}  // namespace

int main(int argc, char ** argv) {
    const char * engine = std::getenv("SUZU_ENGINE");
    const bool strict = engine && std::string(engine) == "hollow";
    if (argc < 3) { std::fprintf(stderr, "用法：%s <scenarios.txt> <临时目录>\n", argv[0]); return 2; }
    Suite suite;
    std::string err;
    if (!load_suite(argv[1], &suite, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    const fs::path root = fs::u8path(argv[2]);
    std::error_code ec;
    fs::remove_all(root, ec);
    write_shared(root / "shared", suite.words);
    { AbiEngine warm(root / "shared", root / "deployed"); if (!warm.ok()) { std::fprintf(stderr, "核心创建失败\n"); return 1; } }

    int failures = 0, known = 0, n = 0;
    for (const auto & s : suite.scenarios) {
        const fs::path user = root / ("user" + std::to_string(n++));
        fs::create_directories(user);
        fs::copy(root / "deployed" / "build", user / "build", fs::copy_options::recursive, ec);   // 省去重复部署
        std::string why;
        { AbiEngine e(root / "shared", user); why = run_scenario(s, e); }
        if (strict) {
            if (!why.empty()) { std::fprintf(stderr, "[失败] %s：%s\n", s.name.c_str(), why.c_str()); failures++; }
            continue;
        }
        if (s.known.empty() && !why.empty()) { std::fprintf(stderr, "[失败] %s：%s\n", s.name.c_str(), why.c_str()); failures++; }
        if (!s.known.empty() && why.empty()) { std::fprintf(stderr, "[已做到，请去掉 known] %s\n", s.name.c_str()); failures++; }
        if (!s.known.empty() && !why.empty()) { std::printf("[已知偏差] %s：%s（%s）\n", s.name.c_str(), s.known.c_str(), why.c_str()); known++; }
    }
    fs::remove_all(root, ec);
    std::printf("%zu 个场景，%d 个已知偏差，%d 项失败\n", suite.scenarios.size(), known, failures);
    return failures ? 1 : 0;
}
