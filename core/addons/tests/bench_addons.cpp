// 方案工具基准（Release 构建）：tmp/addons-build/bench_addons
// 要求（M1 Pro，接电源）：
//   - 每个 Filter：100 个候选推一遍，中位数 <= 5 us（search <= 20 us）
//   - 全部 Filter 串起来：100 个候选 <= 30 us
//   - 每个 Translator：accepts() 不匹配 <= 50 ns，匹配 translate <= 20 us
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "fakes.h"
#include "pipeline/stage.h"

namespace {

using Clock = std::chrono::steady_clock;
using suzu::pipeline::Filter;
using suzu::pipeline::InputView;
using suzu::pipeline::Item;
using suzu::pipeline::Origin;
using suzu::pipeline::Sink;
using suzu::pipeline::ToolHost;
using suzu::pipeline::Translator;

struct BenchToolHost : ToolHost {
    t::FakeHost s;
    suzu::logic::SessionHost & session() override { return s; }
    void commit_text(std::string_view) override {}
    void set_input(std::string_view) override {}
    void clear_composition() override {}
    void refresh() override {}
    const Item * highlighted() const override { return nullptr; }
};

struct NullSink : Sink {
    size_t count = 0;
    void push(Item &&) override { ++count; }
};

double median_ns(std::vector<double> & samples) {
    std::sort(samples.begin(), samples.end());
    size_t n = samples.size();
    return n % 2 ? samples[n / 2] : 0.5 * (samples[n / 2 - 1] + samples[n / 2]);
}

// 运行 rounds 次，每次跑 batch 轮，返回单轮中位数（纳秒）
double measure_ns(int warmup, int rounds, int batch, const std::function<void()> & fn) {
    for (int i = 0; i < warmup; ++i) fn();
    std::vector<double> samples;
    samples.reserve(rounds);
    for (int r = 0; r < rounds; ++r) {
        auto t0 = Clock::now();
        for (int b = 0; b < batch; ++b) fn();
        auto t1 = Clock::now();
        double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / batch;
        samples.push_back(ns);
    }
    return median_ns(samples);
}

std::vector<Item> make_sample_cands(size_t n) {
    std::vector<Item> v;
    v.reserve(n);
    const char * words[] = {"你好", "测试", "中国", "输入法", "hello", "world", "Apple", "计算机", "程序", "开发"};
    for (size_t i = 0; i < n; ++i) {
        Item it;
        it.cand.text = words[i % 10];
        if (i >= 10) it.cand.text += std::to_string(i / 10);
        it.cand.type = (i % 5 == 0) ? "sentence" : "phrase";
        it.cand.preedit = "ni hao ce shi";
        it.origin = (i % 7 == 0) ? Origin::Derived : Origin::Rime;
        if (it.origin == Origin::Derived) it.genuine = "你好";
        v.push_back(std::move(it));
    }
    return v;
}

void bench_filter(const char * label, Filter & f, const std::string & raw_in, const std::vector<Item> & src) {
    std::string compact;
    for (char c : raw_in) if (c != ' ') compact.push_back(c);
    InputView iv{raw_in, compact, 1};
    // 预备可移动副本
    std::vector<Item> buf;
    buf.reserve(src.size());
    NullSink sink;
    double ns = measure_ns(50, 31, 50, [&]() {
        buf = src;
        sink.count = 0;
        f.reset(iv);
        for (auto & it : buf) f.push(std::move(it), sink);
        f.flush(sink);
    });
    // 减去纯 vector 拷贝开销
    double copy_ns = measure_ns(50, 31, 50, [&]() {
        buf = src;
        sink.count += buf.size();
    });
    double net_us = std::max(0.0, ns - copy_ns) / 1000.0;
    std::printf("  %-26s : %6.2f us (100 cands, out=%zu)\n", label, net_us, sink.count);
}

void bench_translator(const char * label, Translator & tr, const std::string & miss_in, const std::string & hit_in) {
    InputView iv_miss{miss_in, miss_in, 1};
    InputView iv_hit{hit_in, hit_in, 1};
    volatile bool sink_b = false;
    double miss_ns = measure_ns(200, 31, 5000, [&]() {
        sink_b = tr.accepts(iv_miss);
    });
    std::vector<Item> out;
    out.reserve(32);
    double hit_ns = measure_ns(50, 31, 200, [&]() {
        out.clear();
        if (tr.accepts(iv_hit)) tr.translate(iv_hit, out);
    });
    (void)sink_b;
    std::printf("  %-26s : miss=%5.1f ns | hit=%6.2f us (out=%zu)\n", label, miss_ns, hit_ns / 1000.0, out.size());
}

}  // namespace

int main() {
    std::printf("=== Suzu Addons Benchmark ===\n");
    BenchToolHost host;
    auto cands100 = make_sample_cands(100);

    if (auto f = suzu::addons::make_filter("cold_word_drop.filter")) {
        std::string bdir = "/tmp/suzu_bench_cwd";
        std::filesystem::create_directories(bdir + "/suzu");
        {
            std::ofstream ofs(bdir + "/suzu/cold_word_drop.tsv", std::ios::binary | std::ios::trunc);
            ofs << "drop\t测试2\nhide\t苹果\tnihaoceshi\nreduce\t你好\tnihaoceshi\n";
        }
        host.s.ud = bdir;
        f->configure(host);
        bench_filter("cold_word_drop.filter", *f, "ni hao ce shi", cands100);
        std::filesystem::remove_all(bdir);
    }
    if (auto f = suzu::addons::make_filter("corrector")) {
        f->configure(host);
        auto cands = cands100;
        for (size_t i = 0; i < cands.size(); i += 10) {
            cands[i].cand.text = "给予";
            cands[i].cand.comment = "［gei yu］";
        }
        bench_filter("corrector", *f, "gei yu", cands);
    }
    if (auto f = suzu::addons::make_filter("autocap_filter")) {
        f->configure(host);
        bench_filter("autocap_filter", *f, "Hello", cands100);
    }
    if (auto f = suzu::addons::make_filter("v_filter")) {
        f->configure(host);
        bench_filter("v_filter", *f, "va", cands100);
    }
    if (auto f = suzu::addons::make_filter("pin_cand_filter")) {
        host.s.cfg.lists["pin_cand_filter"] = {"ni hao ce shi\t你好 测试", "ta\t他 她 它"};
        f->configure(host);
        bench_filter("pin_cand_filter", *f, "ni hao ce shi", cands100);
    }
    if (auto f = suzu::addons::make_filter("cn_en_spacer")) {
        f->configure(host);
        bench_filter("cn_en_spacer", *f, "ni hao", cands100);
    }
    if (auto f = suzu::addons::make_filter("model_badge_filter")) {
        std::string bdir = "/tmp/suzu_bench_mb";
        std::filesystem::create_directories(bdir);
        {
            std::ofstream ofs(bdir + "/wanxiang-lts-zh-hans.gram");
            ofs << "x";
        }
        host.s.ud = bdir;
        f->configure(host);
        bench_filter("model_badge_filter", *f, "ni hao", cands100);
        std::filesystem::remove_all(bdir);
    }
    if (auto f = suzu::addons::make_filter("emoji_defer_filter")) {
        host.s.ud.clear();
        host.s.cfg.v["menu/page_size"] = "5";
        f->configure(host);
        auto cands = cands100;
        for (size_t i = 0; i < cands.size(); i += 7) {
            cands[i].cand.text = "😄";
            cands[i].cand.type = "simplified";
        }
        bench_filter("emoji_defer_filter", *f, "ni hao", cands);
    }
    if (auto f = suzu::addons::make_filter("long_word_filter")) {
        f->configure(host);
        bench_filter("long_word_filter", *f, "jie", cands100);
    }
    if (auto f = suzu::addons::make_filter("reduce_english_filter")) {
        host.s.cfg.v["reduce_english_filter/idx"] = "3";
        host.s.cfg.v["reduce_english_filter/mode"] = "all";
        f->configure(host);
        bench_filter("reduce_english_filter", *f, "and", cands100);
    }
    std::printf("--- Translators ---\n");
    if (auto tr = suzu::addons::make_translator("date_translator")) {
        tr->configure(host);
        bench_translator("date_translator", *tr, "nihao", "rqzh");
    }
    if (auto tr = suzu::addons::make_translator("uuid")) {
        tr->configure(host);
        bench_translator("uuid", *tr, "nihao", "uuid");
    }
    if (auto tr = suzu::addons::make_translator("unicode")) {
        host.s.cfg.v["recognizer/patterns/unicode"] = "^U[a-f0-9]+";
        tr->configure(host);
        bench_translator("unicode", *tr, "nihao", "U62fc");
    }
    return 0;
}
