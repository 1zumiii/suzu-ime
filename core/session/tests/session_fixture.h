// 会话测试共用的夹具：假的推理后端、一本小词典、只写临时目录的会话。
#pragma once
#include "session/pipeline_session.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#include "session/flat_config.h"

namespace fs = std::filesystem;
using namespace suzu;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

fs::path g_dir;

// 只有打分与生成的后端：favour 里的词得高分
struct FakeAi final : logic::AiBackend {
    std::map<std::string, double> favour;
    std::vector<std::string> generated;
    std::string context;
    bool is_ready() override { return true; }
    bool has_host_context() const override { return true; }
    std::optional<std::string> llm_context() override { return context; }
    bool prepare(const std::string &) override { return true; }
    logic::ScoreOutcome score(const std::string &, const std::vector<std::string> & cands, bool) override {
        logic::ScoreOutcome o;
        o.ok = true;
        for (const auto & c : cands) { const auto it = favour.find(c); o.scores[c] = it == favour.end() ? -20.0 : it->second; }
        o.rank = cands;
        std::stable_sort(o.rank.begin(), o.rank.end(), [&](const auto & a, const auto & b) { return o.scores[a] > o.scores[b]; });
        return o;
    }
    bool has_generate() const override { return !generated.empty(); }
    logic::GenOutcome generate(const std::string &, const std::string &, int, bool) override {
        logic::GenOutcome o;
        o.ok = true;
        int r = 0;
        for (const auto & w : generated) o.words.push_back({w, favour.count(w) ? favour[w] : -20.0, ++r});
        return o;
    }
};

const char kConfig[] =
    "menu/page_size=5\n"
    "speller/initials=zyxABC\n"
    "translator/dictionary=t\n"
    "engine/filters/@0=suzu_native_slot@recent\n"
    "engine/filters/@1=simplifier@emoji\n"
    "engine/filters/@2=suzu_native_slot@filter:corrector\n"
    "engine/filters/@3=suzu_native_slot@filter:cold_word_drop.filter\n"
    "engine/translators/@0=script_translator\n"
    "engine/translators/@1=suzu_native_translator@date_translator\n"
    "engine/processors/@0=suzu_native_processor@select_character\n"
    "engine/processors/@1=speller\n"
    "engine/processors/@3=suzu_native_processor@cold_word_drop.processor\n"
    "engine/processors/@2=suzu_native_processor@digit_sep_cn\n"
    "date_translator/date=rq\n"
    "key_binder/select_first_character=bracketleft\n"
    "key_binder/select_last_character=bracketright\n"
    "punctuator/digit_separators=,.:\n"
    "punctuator/half_shape/,=，\n"
    "punctuator/half_shape/\"/pair/@0=“\n"
    "punctuator/half_shape/[=【\n"
    "punctuator/half_shape/</@0=《\n"
    "punctuator/half_shape/</@1=〈\n"
    "punctuator/half_shape/\"/pair/@1=”\n"
    "recognizer/patterns/email=^[A-Za-z][-_.0-9A-Za-z]*@.*$\n"
    "llm_rerank/ranker=unified\n";

struct Fixture {
    std::shared_ptr<const input::WordIndex> lex;
    std::shared_ptr<session::FlatConfig> config = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(kConfig));
    std::unique_ptr<input::Core> core;
    logic::SessionState state;
    FakeAi ai;
    session::Env env;
    explicit Fixture(const std::string & name) {
        const fs::path dir = g_dir / name;
        fs::create_directories(dir);
        const fs::path dict = dir / "t.dict.yaml";
        std::ofstream(dict, std::ios::binary) <<
            "---\nname: t\n...\n公式\tgong shi\t900\n公事\tgong shi\t500\n攻势\tgong shi\t400\n工时\tgong shi\t300\n公\tgong\t900\n工\tgong\t800\n"
            "式\tshi\t500\n事\tshi\t800\n是\tshi\t9000\n你\tni\t900\n好\thao\t900\n你好\tni hao\t900\n拟\tni\t100\n号\thao\t400\n毫\thao\t200\n";
        std::string err;
        lex = input::WordIndex::build({dict.u8string()}, &err);
        if (!lex) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
        std::vector<std::string> syl;
        for (uint16_t i = 0; i < lex->syllable_count(); i++) syl.push_back(lex->syllable(i));
        core = std::make_unique<input::Core>(lex, std::make_shared<input::FullPinyin>(syl), session::read_options(*config));
        env.schema_id = "t_" + name;            // 业务层按方案缓存配置，各用例分开
        env.user_dir = dir.u8string();
        env.shared_dir = env.user_dir;
        env.config = config;
        env.ai = &ai;
    }
    session::PipelineSession make() { return session::PipelineSession(*core, state, env); }
};

input::Output type(session::PipelineSession & s, const std::string & keys) {
    input::Output o = s.view();
    for (char c : keys) o = s.key(static_cast<unsigned char>(c), 0);
    return o;
}
std::string top(const input::Output & o) { return o.view.candidates.empty() ? "" : o.view.candidates[0]; }
bool has(const input::Output & o, const std::string & t) {
    return std::find(o.view.candidates.begin(), o.view.candidates.end(), t) != o.view.candidates.end();
}

}  // namespace
