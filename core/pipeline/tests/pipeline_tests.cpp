// 流水线运行器单测：惰性拉取、翻页续跑、翻译器插入位置、未启用的过滤器跳过、配置代数。
#include "harness.h"
#include "pipeline/runner.h"

using namespace suzu::pipeline;

namespace {

struct VecSource : Source {
    std::vector<Item> v;
    size_t i = 0;
    bool next(Item & out) override {
        if (i >= v.size()) return false;
        out = v[i++];
        return true;
    }
};

VecSource numbers(int n) {
    VecSource s;
    for (int i = 0; i < n; ++i) s.v.push_back(t::item("c" + std::to_string(i)));
    return s;
}

// 把含 "drop" 的去掉，并把前 k 个里的 c1 挪到 c2 后面（缓存 1 个）
struct SwapFilter : Filter {
    int configured = 0, resets = 0;
    bool on = true;
    std::vector<Item> held;
    const char * name() const override { return "swap"; }
    void configure(ToolHost &) override { configured++; }
    bool active(const InputView &) override { return on; }
    void reset(const InputView &) override { resets++; held.clear(); }
    void push(Item && it, Sink & out) override {
        if (it.cand.text == "c1") { held.push_back(std::move(it)); return; }
        out.push(std::move(it));
        if (!held.empty()) { out.push(std::move(held.back())); held.clear(); }
    }
    void flush(Sink & out) override { for (auto & h : held) out.push(std::move(h)); held.clear(); }
    int cap() const override { return 1; }
};

struct Tag : Filter {
    const char * name() const override { return "tag"; }
    void configure(ToolHost &) override {}
    void reset(const InputView &) override {}
    void push(Item && it, Sink & out) override { it.cand.comment += "#"; out.push(std::move(it)); }
    void flush(Sink &) override {}
    int cap() const override { return 0; }
};

struct Date : Translator {
    int ord = 0;
    std::string text = "T";
    const char * name() const override { return "date"; }
    void configure(ToolHost &) override {}
    bool accepts(const InputView & in) const override { return !in.input.empty() && in.input[0] == 'r'; }
    void translate(const InputView &, std::vector<Item> & out) override {
        out.push_back(t::item(text, "date", "", Origin::Tool));
    }
    int order() const override { return ord; }
};

}  // namespace

TCASE("lazy fill and page continuation") {
    t::FakeToolHost host;
    Pipeline p;
    auto f = std::make_unique<SwapFilter>();
    auto * fp = f.get();
    p.add_filter(std::move(f));
    p.add_filter(std::make_unique<Tag>());
    p.reconfigure(host, 1);
    auto src = numbers(100);
    t::Input in("nihao");
    p.begin(in.view(), src);
    CHECK_EQ(p.fill(3), size_t(3));
    CHECK_EQ(t::join(t::texts(p.items())), std::string("c0,c2,c1"));
    CHECK_EQ(p.pulled(), size_t(3));
    CHECK_EQ(p.items()[0].cand.comment, std::string("#"));
    // 翻页：接着拉，不从头
    CHECK_EQ(p.fill(6), size_t(6));
    CHECK_EQ(p.pulled(), size_t(6));
    CHECK_EQ(t::join(t::texts(p.items())), std::string("c0,c2,c1,c3,c4,c5"));
    CHECK_EQ(fp->resets, 1);
    CHECK(!p.exhausted());
    // 拉完
    CHECK_EQ(p.fill(1000), size_t(100));
    CHECK(p.exhausted());
}

TCASE("flush at end of source") {
    t::FakeToolHost host;
    Pipeline p;
    p.add_filter(std::make_unique<SwapFilter>());
    p.reconfigure(host, 1);
    auto src = numbers(2);
    t::Input in("a");
    p.begin(in.view(), src);
    CHECK_EQ(p.fill(9), size_t(2));
    CHECK_EQ(t::join(t::texts(p.items())), std::string("c0,c1"));
    CHECK(p.exhausted());
}

TCASE("translator position and accepts") {
    t::FakeToolHost host;
    Pipeline p;
    auto d0 = std::make_unique<Date>();
    auto d2 = std::make_unique<Date>();
    d2->ord = 2;
    d2->text = "U";
    p.add_translator(std::move(d0));
    p.add_translator(std::move(d2));
    p.reconfigure(host, 1);
    auto src = numbers(5);
    t::Input in("rq");
    p.begin(in.view(), src);
    p.fill(4);
    CHECK_EQ(t::join(t::texts(p.items())), std::string("T,c0,c1,U"));
    CHECK_EQ(p.pulled(), size_t(2));
    // 不匹配：没有翻译器候选
    auto src2 = numbers(3);
    t::Input in2("ni");
    p.begin(in2.view(), src2);
    p.fill(10);
    CHECK_EQ(t::join(t::texts(p.items())), std::string("c0,c1,c2"));
    // 上游比 order 短：翻译器候选排在最后
    auto src3 = numbers(1);
    p.begin(in.view(), src3);
    p.fill(10);
    CHECK_EQ(t::join(t::texts(p.items())), std::string("T,c0,U"));
}

TCASE("inactive filter skipped and reconfigure by generation") {
    t::FakeToolHost host;
    Pipeline p;
    auto f = std::make_unique<SwapFilter>();
    auto * fp = f.get();
    fp->on = false;
    p.add_filter(std::move(f));
    p.reconfigure(host, 1);
    p.reconfigure(host, 1);
    CHECK_EQ(fp->configured, 1);
    p.reconfigure(host, 2);
    CHECK_EQ(fp->configured, 2);
    auto src = numbers(3);
    t::Input in("a");
    p.begin(in.view(), src);
    p.fill(3);
    CHECK_EQ(t::join(t::texts(p.items())), std::string("c0,c1,c2"));
    CHECK_EQ(fp->resets, 0);
}
// 流水线运行器单测。
// 用法：suzu_pipeline_tests <临时目录> [用例名包含的文字]（目录会被清空重建；给了第二个参数就只跑名字含它的用例）
#include "test_util.h"

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：suzu_pipeline_tests <临时目录> [用例名包含的文字]\n"); return 2; }
    t::init_root(argv[1]);
    const std::string only = argc > 2 ? argv[2] : "";
    for (auto & c : t::cases()) {
        if (!only.empty() && std::string(c.name).find(only) == std::string::npos) continue;
        t::g_case = c.name;
        c.fn();
    }
    std::printf("%d 项检查，%d 项失败\n", t::g_checks, t::g_failed);
    return t::g_failed == 0 ? 0 : 1;
}
