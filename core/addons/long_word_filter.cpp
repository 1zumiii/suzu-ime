// 移植自 rime-ice lua/long_word_filter.lua（GPL-3.0）
#include "addons/long_word_filter.h"

#include <string>
#include <string_view>
#include <vector>

#include "logic/utf8.h"

namespace suzu::addons {
namespace {

inline bool has_ascii_alnum(std::string_view s) {
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if ((uc >= '0' && uc <= '9') || (uc >= 'A' && uc <= 'Z') || (uc >= 'a' && uc <= 'z')) return true;
    }
    return false;
}

class LongWordFilter final : public pipeline::Filter {
public:
    explicit LongWordFilter(std::string_view ns) : ns_(ns.empty() ? "long_word_filter" : ns) {}
    const char * name() const override { return "long_word_filter"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        count_ = cfg.get_int(ns_ + "/count").value_or(2);
        idx_ = cfg.get_int(ns_ + "/idx").value_or(4);
        if (count_ < 0) count_ = 0;
        if (idx_ < 1) idx_ = 1;
        deferred_.reserve(static_cast<size_t>(cap()) + 2);
    }

    bool active(const pipeline::InputView &) override { return count_ > 0; }

    void reset(const pipeline::InputView &) override {
        first_len_ = 0;
        done_ = 0;
        pos_ = 1;
        passthrough_ = (count_ <= 0);
        waiting_trailing_derived_ = false;
        last_action_ = LastAction::None;
        last_base_.clear();
        deferred_.clear();
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (passthrough_) {
            out.push(std::move(it));
            return;
        }
        if (waiting_trailing_derived_) {
            if (it.origin == pipeline::Origin::Derived && it.base_text() == last_base_) {
                if (last_action_ == LastAction::Yield) out.push(std::move(it));
                else deferred_.push_back(std::move(it));
                return;
            }
            flush_deferred(out);
            passthrough_ = true;
            out.push(std::move(it));
            return;
        }

        // 派生候选跟随上一个同 base_text() 的原候选，不单独提升、不单独计数
        if (it.origin == pipeline::Origin::Derived) {
            if (last_action_ != LastAction::None && it.base_text() == last_base_) {
                if (last_action_ == LastAction::Yield) out.push(std::move(it));
                else deferred_.push_back(std::move(it));
                return;
            }
            // 独立出现的派生候选：不单独提升，head 段直接放行，否则延后
            if (pos_ < idx_) {
                out.push(std::move(it));
            } else {
                deferred_.push_back(std::move(it));
            }
            return;
        }

        const std::string & text = it.cand.text;
        int len = logic::utf8_len(text);
        if (first_len_ < 1) first_len_ = len;

        last_base_ = text;
        if (pos_ < idx_) {
            ++pos_;
            last_action_ = LastAction::Yield;
            out.push(std::move(it));
        } else if (len <= first_len_ || has_ascii_alnum(text)) {
            last_action_ = LastAction::Defer;
            deferred_.push_back(std::move(it));
        } else {
            last_action_ = LastAction::Yield;
            out.push(std::move(it));
            ++done_;
        }

        if (done_ == count_ || static_cast<int>(deferred_.size()) > cap()) {
            waiting_trailing_derived_ = true;
        }
    }

    void flush(pipeline::Sink & out) override {
        if (!passthrough_) {
            flush_deferred(out);
            passthrough_ = true;
        }
    }

    int cap() const override { return 50; }

private:
    void flush_deferred(pipeline::Sink & out) {
        for (auto & d : deferred_) out.push(std::move(d));
        deferred_.clear();
        waiting_trailing_derived_ = false;
    }

    enum class LastAction : uint8_t { None, Yield, Defer };
    std::string ns_;
    int count_ = 2;
    int idx_ = 4;
    int first_len_ = 0;
    int done_ = 0;
    int pos_ = 1;
    bool passthrough_ = false;
    bool waiting_trailing_derived_ = false;
    LastAction last_action_ = LastAction::None;
    std::string last_base_;
    std::vector<pipeline::Item> deferred_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_long_word_filter(std::string_view ns) {
    return std::make_unique<LongWordFilter>(ns);
}

}  // namespace suzu::addons
