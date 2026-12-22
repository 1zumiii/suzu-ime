// 用与现有引擎同一份契约场景检验新输入核心。标了 known 的场景是旧引擎的偏差，这里同样必须通过。
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#include "contract/contract.h"
#include "input/session.h"

namespace fs = std::filesystem;
using namespace suzu;
using namespace suzu::contract;

namespace {

class InputEngine final : public Engine {
public:
    InputEngine(const std::vector<Word> & words, fs::path dir) : dir_(std::move(dir)) {
        fs::remove_all(dir_);
        fs::create_directories(dir_);
        const fs::path dict = dir_ / "words.dict.yaml";
        {
            std::ofstream out(dict, std::ios::binary);
            out << "---\nname: words\n...\n";
            for (const auto & w : words) {
                if (w.tool) { std::string c; for (char ch : w.code) if (ch != ' ') c += ch; tools_.push_back(c); }
                else out << w.text << '\t' << w.code << '\t' << w.weight << '\n';
            }
        }
        std::string err;
        auto lex = input::WordIndex::build({dict.u8string()}, &err);
        if (!lex) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
        lex_ = lex;
        restart();
    }

    View press(int s, int key, int mods) override {
        const bool eat = input::decide_key(at(s).view().view.policy, key, mods);
        auto o = at(s).key(key, mods);
        if (eat != o.handled) { std::fprintf(stderr, "预判与实际不一致：键 %#x\n", key); std::exit(1); }
        return view(o);
    }
    View select(int s, uint64_t token, int i) override { return view(at(s).select(token, i)); }
    View forget(int s, uint64_t token, int i) override { return view(at(s).forget(token, i)); }
    View blur(int s) override { return view(at(s).blur()); }
    View peek(int s) override { return view(at(s).view()); }
    void receipt(int, uint64_t id, bool ok) override { core_->receipt(id, ok); }
    View late_result(int s, const std::string & input, const std::string & text) override {
        return view(at(s).promote(queries_[input], text));
    }
    int learned(const std::string & text) override { return core_->words().count(text); }
    bool restore(const std::string & text, const std::string & code) override { return core_->words().restore({code, text}); }
    void restart() override {
        sessions_.clear();
        core_.reset();
        input::Options opt;
        opt.extras = [this](const std::string & code, const std::string &) {
            std::vector<input::Extra> out;
            for (const auto & t : tools_) if (t == code) { out.emplace_back(); out.back().cand.text = "<" + t + ">"; }
            return out;
        };
        std::vector<std::string> syl;
        for (size_t i = 0; i < lex_->syllable_count(); i++) syl.push_back(lex_->syllable(static_cast<uint16_t>(i)));
        core_ = std::make_unique<input::Core>(lex_, std::make_shared<input::FullPinyin>(syl), opt);
        std::string err;
        if (!core_->words().open((dir_ / "user.tsv").u8string(), &err)) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
    }

private:
    input::Session & at(int s) {
        auto & p = sessions_[s];
        if (!p) p = std::make_unique<input::Session>(*core_);
        return *p;
    }
    View view(const input::Output & o) {
        queries_[o.view.rest] = o.view.query_id;
        return {o.handled, o.commit, o.commit_id, o.view.picked + o.view.rest, o.view.candidates, o.view.page_token};
    }
    fs::path dir_;
    std::vector<std::string> tools_;
    std::shared_ptr<const input::WordIndex> lex_;
    std::unique_ptr<input::Core> core_;
    std::map<int, std::unique_ptr<input::Session>> sessions_;
    std::map<std::string, uint64_t> queries_;
};

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 3) { std::fprintf(stderr, "用法：%s <scenarios.txt> <临时目录>\n", argv[0]); return 2; }
    Suite suite;
    std::string err;
    if (!load_suite(argv[1], &suite, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    int failures = 0;
    for (const auto & s : suite.scenarios) {
        InputEngine e(suite.words, fs::u8path(argv[2]));
        const std::string why = run_scenario(s, e);
        if (!why.empty()) { std::fprintf(stderr, "[失败] %s：%s\n", s.name.c_str(), why.c_str()); failures++; }
    }
    std::printf("%zu 个场景，%d 项失败\n", suite.scenarios.size(), failures);
    return failures ? 1 : 0;
}
