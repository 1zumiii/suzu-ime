// 工具单测的公共部分：假 ToolHost、把候选推过 Filter 并收集输出、记录上游被拉了多少个（检查惰性）。
#pragma once
#include <string>
#include <vector>

#include "fakes.h"
#include "pipeline/stage.h"
#include "test_util.h"

namespace t {

using suzu::pipeline::InputView;
using suzu::pipeline::Item;
using suzu::pipeline::Origin;

struct FakeToolHost : suzu::pipeline::ToolHost {
    FakeHost s;
    std::vector<std::string> commits;
    std::string input_set;
    bool cleared = false;
    int refreshed = 0;
    const Item * hl = nullptr;
    SessionHost & session() override { return s; }
    void commit_text(std::string_view text) override { commits.emplace_back(text); }
    void set_input(std::string_view in) override { input_set = std::string(in); s.in = input_set; }
    void clear_composition() override { cleared = true; s.in.clear(); }
    void refresh() override { refreshed++; }
    const Item * highlighted() const override { return hl; }
    std::vector<std::string> tags;
    std::vector<std::pair<int, int>> sent;
    bool first_segment_has_tag(std::string_view tag) const override {
        for (const auto & t : tags)
            if (t == tag) return true;
        return false;
    }
    void send_key(int keycode, int mask) override { sent.emplace_back(keycode, mask); }
};

inline Item item(const std::string & text, const std::string & type = "phrase", const std::string & preedit = "",
                 Origin o = Origin::Rime) {
    Item it;
    it.cand.text = text;
    it.cand.type = type;
    it.cand.preedit = preedit;
    it.origin = o;
    return it;
}

struct Collect : suzu::pipeline::Sink {
    std::vector<Item> out;
    void push(Item && it) override { out.push_back(std::move(it)); }
};

// 输入视图：input_compact 由 input 去空格得到（流水线也是这样算的）
struct Input {
    std::string raw, compact;
    explicit Input(std::string s) : raw(std::move(s)) {
        for (char c : raw) if (c != ' ') compact.push_back(c);
    }
    InputView view(uint32_t gen = 1) const { return {raw, compact, gen}; }
};

// 把 src 依次推过 f，直到输出够 want 个或上游用完。返回输出；pulled 是实际推入的上游候选数。
// want 很小时 pulled 应当接近 want + f.cap()，否则说明工具在“先拉完再处理”。
inline std::vector<Item> run_filter(suzu::pipeline::Filter & f, const Input & in, std::vector<Item> src, size_t want,
                                    size_t * pulled = nullptr) {
    Collect c;
    auto v = in.view();
    f.reset(v);
    size_t i = 0;
    for (; i < src.size() && c.out.size() < want; ++i) f.push(std::move(src[i]), c);
    if (i == src.size()) f.flush(c);
    if (pulled) *pulled = i;
    return std::move(c.out);
}

inline std::vector<std::string> texts(const std::vector<Item> & v) {
    std::vector<std::string> r;
    for (auto & it : v) r.push_back(it.cand.text);
    return r;
}

inline std::string join(const std::vector<std::string> & v) {
    std::string s;
    for (auto & x : v) { if (!s.empty()) s += ","; s += x; }
    return s;
}

}  // namespace t
