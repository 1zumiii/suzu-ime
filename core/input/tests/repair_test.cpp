// 规则表之外的手误：编码错了一键时补出原来的读法，正常输入、没打完的输入和简拼不受影响。
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "input/session.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "[失败] 第 %d 行：%s\n", __LINE__, #x); g_failed++; } } while (0)

std::shared_ptr<const WordIndex> load(const fs::path & dir) {
    const fs::path p = dir / "t.dict.yaml";
    std::ofstream(p, std::ios::binary) << "---\nname: t\n...\n"
        "你\tni\t400\n好\thao\t300\n你好\tni hao\t900\n中\tzhong\t300\n国\tguo\t300\n中国\tzhong guo\t800\n中国人\tzhong guo ren\t500\n人\tren\t300\n"
        "喜\txi\t200\n欢\thuan\t200\n喜欢\txi huan\t700\n喜欢你\txi huan ni\t300\n欢\thuan\t100\n那\tna\t300\n哈\tha\t200\n欧\tou\t100\n";
    std::string err;
    auto lex = WordIndex::load({p.u8string()}, (dir / "cache").u8string(), &err);
    if (!lex) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(2); }
    return lex;
}

std::shared_ptr<const RuleSpelling> spelling(const WordIndex & lex, bool typo_rules = true, bool slips = true) {
    std::vector<std::string> v;
    for (uint16_t i = 0; i < lex.syllable_count(); i++) v.push_back(lex.syllable(i));
    RuleSpelling::Options so;
    so.typo_rules = typo_rules;
    so.slips = slips;
    return std::make_shared<RuleSpelling>(v, std::vector<std::string>{"abbrev/^([a-z]).+$/$1/", "abbrev/^([zcs]h).+$/$1/"}, so);
}

bool repaired(const Spelling & sp, const std::string & code) {
    const auto g = sp.parse(code, 0, PairCosts{});
    return std::any_of(g.out.begin(), g.out.end(), [](const auto & v) {
        return std::any_of(v.begin(), v.end(), [](const SyllableEdge & e) { return e.match == Match::Repair; });
    });
}

struct Scored : Extension {      // 只报告“还要由模型打分”，候选原样给出
    Base base;
    size_t at = 0;
    bool scored() const override { return true; }
    void begin(Base b) override { base = std::move(b); at = 0; }
    bool next(Item & out) override {
        const Candidate * c = base(at);
        if (c) out = {*c, static_cast<int>(at++), false};
        return c != nullptr;
    }
};

void type(Session & s, const std::string & code) {
    s.key(kEscape, 0);
    for (char c : code) s.key(static_cast<unsigned char>(c), 0);
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path dir = fs::u8path(argv[1]);
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto lex = load(dir);
    const auto sp = spelling(*lex);

    for (const char * code : {"nihao", "zhongguo", "zhonggu", "zhongg", "nih", "zhg", "nh", "ni'hoa", "Nihoa", "nho", "vnihao"}) CHECK(!repaired(*sp, code));
    for (const char * code : {"nhiao", "inhao", "zhonguo", "zhognguo", "zhonggguo", "zhongfuo", "nihaoi"}) CHECK(repaired(*sp, code));
    CHECK(!repaired(*spelling(*lex, false), "nhiao"));      // 双拼、九键没有误触容错
    CHECK(!repaired(*spelling(*lex, true, false), "nhiao"));

    Options opt;
    opt.page_size = 9;
    Core core(lex, sp, opt);
    Session s(core);
    const auto find = [&](const std::string & code, const std::string & text) {
        type(s, code);
        const auto & c = s.view().view.candidates;
        const auto it = std::find(c.begin(), c.end(), text);
        return it == c.end() ? -1 : static_cast<int>(it - c.begin());
    };
    CHECK(find("nhiao", "你好") >= 0);                       // 打反，跨音节
    CHECK(find("inhao", "你好") >= 0);                       // 打反，同一音节
    CHECK(find("zhonguo", "中国") >= 0);                     // 少打
    CHECK(find("zhonggguo", "中国") >= 0);                   // 多打
    CHECK(find("zhongfuo", "中国") >= 0);                    // 邻键
    CHECK(find("zhongfuo", "中国人") < 0);                   // 不再从猜出来的读法往下接长词
    for (int i = find("nhiao", "你好"); i > 0; i--) s.key(kDown, 0);
    CHECK((s.view().view.cuts == std::vector<uint32_t>{2, 5}));   // 分界仍在两个音节之间

    // 混着打的简拼也像多打了一键：交给模型排时，猜的那个不做第一个，分数也不高于第一个
    CHECK(find("xhuanni", "喜欢你") == 0);
    Scored ext;
    Session m(core, &ext);
    type(m, "zhonggguo");
    const auto & c = m.view().view.candidates;
    CHECK(!c.empty() && c[0] != "中国" && std::find(c.begin(), c.end(), "中国") != c.end());

    std::printf("%d 项失败\n", g_failed);
    return g_failed ? 1 : 0;
}
