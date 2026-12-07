// 移植自 rime-ice lua/v_filter.lua（GPL-3.0）
#include "addons/v_filter.h"

#include <string_view>
#include <vector>

#include "logic/utf8.h"

namespace suzu::addons {
namespace {

bool is_v_special(std::string_view s) {
    if (s == "Vs.") return true;
    // "0️⃣" .. "9️⃣": ASCII '0'-'9' + U+FE0F (\xef\xb8\x8f) + U+20E3 (\xe2\x83\xa3)，共 7 字节
    if (s.size() == 7 && s[0] >= '0' && s[0] <= '9' &&
        s.compare(1, 6, "\xef\xb8\x8f\xe2\x83\xa3") == 0) {
        return true;
    }
    return false;
}

class VFilter final : public pipeline::Filter {
public:
    const char * name() const override { return "v_filter"; }
    void configure(pipeline::ToolHost &) override { deferred_.reserve(static_cast<size_t>(cap())); }

    bool active(const pipeline::InputView & in) override {
        return in.input.size() == 2 && in.input[0] == 'v';
    }

    void reset(const pipeline::InputView & in) override {
        enabled_ = (in.input.size() == 2 && in.input[0] == 'v');
        deferred_.clear();
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (!enabled_) {
            out.push(std::move(it));
            return;
        }
        if (is_v_special(it.cand.text) || logic::utf8_len(it.cand.text) == 1) {
            out.push(std::move(it));
            return;
        }
        if (static_cast<int>(deferred_.size()) < cap()) {
            deferred_.push_back(std::move(it));
        } else {
            out.push(std::move(it));
        }
    }

    void flush(pipeline::Sink & out) override {
        for (auto & d : deferred_) out.push(std::move(d));
        deferred_.clear();
    }

    int cap() const override { return 64; }

private:
    bool enabled_ = false;
    std::vector<pipeline::Item> deferred_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_v_filter() {
    return std::make_unique<VFilter>();
}

}  // namespace suzu::addons
