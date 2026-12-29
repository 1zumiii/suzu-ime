// 混输词图：小写英文不能把 zh、ch、sh 从中间切开
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>

#include "lexicon/lexicon.h"
#include "model/vocab.h"

using namespace suzu;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); failed++; } } while (0)

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const std::string dir = std::string(argv[1]) + "/mixed_lattice_";
    { std::ofstream(dir + "vocab.txt", std::ios::binary) << "[PAD]\n[UNK]\n[BOS]\n选\n择\n中\n项\n向\n不\n是\n"; }
    { std::ofstream(dir + "zh.dict.yaml", std::ios::binary) << "---\nname: t\n...\n选择\txuan ze\t100\n选中\txuan zhong\t100\n选\txuan\t50\n择\tze\t50\n中\tzhong\t90\n项\txiang\t60\n向\txiang\t70\n不是\tbu shi\t100\n不\tbu\t90\n是\tshi\t90\n"; }
    { std::ofstream(dir + "en.dict.yaml", std::ios::binary) << "---\nname: e\n...\nhon\thon\nhome\thome\nbus\tbus\n"; }
    auto vocab = std::make_shared<Vocab>();
    auto lex = std::make_shared<Lexicon>();
    std::string err;
    CHECK(vocab->load(dir + "vocab.txt", &err));
    CHECK(lex->load({dir + "zh.dict.yaml"}, 1, 3, &err));
    lex->load_english({dir + "en.dict.yaml"});
    CHECK(lex->english_size() == 3);
    const auto snap = LexiconSnapshot::make(lex, lex->bind(vocab));
    CHECK(snap != nullptr);
    if (!snap) return 1;
    MixedOptions opt;
    opt.lower = opt.lower_ambiguous = true;
    const auto has = [&](const std::string & input, const std::string & word) {
        const Lattice lat = snap->mixed_lattice(input, 7, 3, opt);
        return std::any_of(lat.begin(), lat.end(), [&](const auto & spans) {
            return std::any_of(spans.begin(), spans.end(), [&](const LatticeSpan & sp) {
                return std::any_of(sp.words.begin(), sp.words.end(), [&](const LatticeWord & w) { return w.english && w.text == word; });
            });
        });
    };
    CHECK(!has("xuanzhonxiang", "hon"));   // 漏打 g 的 zhong，不是 xuan z|hon
    CHECK(has("xuanz'honxiang", "hon"));   // 自己隔开的照认
    CHECK(has("xuanhonxiang", "hon"));
    CHECK(has("bushome", "home"));         // shome 读不成拼音，s 是“是”的简拼
    CHECK(has("xuanbushon", "hon"));       // 前面是英文词的结尾
    std::printf(failed ? "%d failed\n" : "ok\n", failed);
    return failed ? 1 : 0;
}
