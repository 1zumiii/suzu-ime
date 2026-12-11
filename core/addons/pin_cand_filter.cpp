// 移植自 rime-ice lua/pin_cand_filter.lua（GPL-3.0）
#include "addons/pin_cand_filter.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "addons/addon_util.h"

namespace suzu::addons {
namespace {

void split_texts(std::string_view texts, std::vector<std::string> & out) {
    out.clear();
    if (texts.find(" > ") != std::string_view::npos) {
        size_t pos = 0;
        while (pos < texts.size()) {
            size_t next = texts.find(" > ", pos);
            std::string_view tok = (next == std::string_view::npos) ? texts.substr(pos) : texts.substr(pos, next - pos);
            if (!tok.empty()) out.emplace_back(tok);
            if (next == std::string_view::npos) break;
            pos = next + 3;
        }
    } else {
        size_t pos = 0;
        while (pos < texts.size()) {
            size_t next = texts.find(' ', pos);
            std::string_view tok = (next == std::string_view::npos) ? texts.substr(pos) : texts.substr(pos, next - pos);
            if (!tok.empty()) out.emplace_back(tok);
            if (next == std::string_view::npos) break;
            pos = next + 1;
        }
    }
}

class PinCandFilter final : public pipeline::Filter {
public:
    explicit PinCandFilter(std::string_view ns) : ns_(ns.empty() ? "pin_cand_filter" : ns) {}
    const char * name() const override { return "pin_cand_filter"; }

    void configure(pipeline::ToolHost & host) override {
        pin_map_.clear();
        auto list = host.session().config().get_list(ns_);
        if (list.empty()) return;

        // 第一遍：收集所有显式定义的完整键（去空格）
        std::set<std::string, std::less<>> explicit_set;
        std::string tmp;
        for (const auto & item : list) {
            auto tab = item.find('\t');
            if (tab == std::string::npos || tab == 0 || tab + 1 >= item.size()) continue;
            std::string_view preedit(item.data(), tab);
            explicit_set.emplace(strip_spaces(preedit, tmp));
        }

        // 第二遍：构建主映射与自动简码映射
        std::vector<std::string> words;
        for (const auto & item : list) {
            auto tab = item.find('\t');
            if (tab == std::string::npos || tab == 0 || tab + 1 >= item.size()) continue;
            std::string_view preedit(item.data(), tab);
            std::string_view texts(item.data() + tab + 1, item.size() - tab - 1);
            split_texts(texts, words);
            if (words.empty()) continue;

            std::string full_key(strip_spaces(preedit, tmp));
            pin_map_[full_key] = words;

            // 含空格时生成最后一个音节的首字母及 zh/ch/sh 简码
            auto last_sp = preedit.rfind(' ');
            if (last_sp != std::string_view::npos && last_sp > 0 && last_sp + 1 < preedit.size()) {
                std::string_view preceding = preedit.substr(0, last_sp);
                std::string_view last_part = preedit.substr(last_sp + 1);
                // 跳过尾部连续空格（对齐 Lua ^(.+)%s(%S+)$）
                if (last_part.find(' ') == std::string_view::npos && !last_part.empty()) {
                    std::string prefix(strip_spaces(preceding, tmp));
                    std::string p1 = prefix;
                    p1.push_back(last_part[0]);

                    std::string p2;
                    if (last_part.size() >= 2 && last_part[1] == 'h' &&
                        (last_part[0] == 'z' || last_part[0] == 'c' || last_part[0] == 's')) {
                        p2 = prefix;
                        p2.append(last_part.data(), 2);
                    }

                    auto add_abbr = [&](const std::string & p) {
                        if (p.empty() || explicit_set.find(p) != explicit_set.end()) return;
                        auto & vec = pin_map_[p];
                        vec.insert(vec.end(), words.begin(), words.end());
                    };
                    add_abbr(p1);
                    add_abbr(p2);
                }
            }
        }
        others_.reserve(static_cast<size_t>(cap()) + 2);
    }

    bool active(const pipeline::InputView & in) override {
        if (pin_map_.empty()) return false;
        for (char c : in.input) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
        }
        return false;
    }

    void reset(const pipeline::InputView & in) override {
        letter_only_.clear();
        letter_only_.reserve(in.input.size());
        for (char c : in.input) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) letter_only_.push_back(c);
        }
        done_ = pin_map_.empty() || letter_only_.empty();
        waiting_trailing_derived_ = false;
        last_pinned_slot_ = 0;
        last_pinned_base_.clear();
        pinned_count_ = 0;
        target_count_ = 0;
        for (auto & slot : pinned_) slot.clear();
        has_primary_.clear();
        others_.clear();
        cached_raw_preedit_.clear();
        cached_texts_ = nullptr;
        has_cached_preedit_ = false;
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (done_) {
            out.push(std::move(it));
            return;
        }
        if (waiting_trailing_derived_) {
            if (it.origin == pipeline::Origin::Derived && it.base_text() == last_pinned_base_) {
                pinned_[last_pinned_slot_].push_back(std::move(it));
                return;
            }
            flush_buffered(out);
            done_ = true;
            out.push(std::move(it));
            return;
        }

        const std::vector<std::string> * texts_ptr = nullptr;
        if (has_cached_preedit_ && it.cand.preedit == cached_raw_preedit_) {
            texts_ptr = cached_texts_;
        } else {
            std::string_view preedit = strip_spaces(it.cand.preedit, preedit_buf_);
            auto map_it = pin_map_.find(preedit);
            cached_raw_preedit_ = it.cand.preedit;
            cached_preedit_compact_.assign(preedit);
            cached_texts_ = (map_it == pin_map_.end()) ? nullptr : &map_it->second;
            has_cached_preedit_ = true;
            texts_ptr = cached_texts_;
        }

        if (!texts_ptr) {
            // 与原 Lua 对齐：若 letter_only == preedit 直接先输出它再 flush，否则放入 others 再 flush
            if (letter_only_ == cached_preedit_compact_) {
                out.push(std::move(it));
                flush_buffered(out);
            } else {
                others_.push_back(std::move(it));
                flush_buffered(out);
            }
            done_ = true;
            return;
        }

        const auto & texts = *texts_ptr;
        if (pinned_.size() < texts.size()) {
            pinned_.resize(texts.size());
        }
        if (has_primary_.size() < texts.size()) {
            has_primary_.resize(texts.size(), 0);
        }
        target_count_ = texts.size();

        const std::string & base = it.base_text();
        size_t match_idx = texts.size();
        for (size_t i = 0; i < texts.size(); ++i) {
            if (texts[i] == base) {
                match_idx = i;
                break;
            }
        }

        if (match_idx < texts.size()) {
            if (it.origin == pipeline::Origin::Derived) {
                // 派生候选跟随原候选所在槽位，不单独计数
                pinned_[match_idx].push_back(std::move(it));
            } else {
                if (!has_primary_[match_idx]) {
                    has_primary_[match_idx] = 1;
                    // 原候选放到该槽位最前面（若已有先到派生候选）
                    pinned_[match_idx].insert(pinned_[match_idx].begin(), std::move(it));
                    ++pinned_count_;
                    if (pinned_count_ >= target_count_) {
                        waiting_trailing_derived_ = true;
                        last_pinned_slot_ = match_idx;
                        last_pinned_base_ = texts[match_idx];
                    }
                } else {
                    others_.push_back(std::move(it));
                }
            }
        } else {
            others_.push_back(std::move(it));
        }

        if (!waiting_trailing_derived_ && static_cast<int>(others_.size()) > cap()) {
            flush_buffered(out);
            done_ = true;
        }
    }

    void flush(pipeline::Sink & out) override {
        if (!done_) {
            flush_buffered(out);
            done_ = true;
        }
    }

    int cap() const override { return 100; }

private:
    void flush_buffered(pipeline::Sink & out) {
        for (auto & slot : pinned_) {
            for (auto & item : slot) {
                item.cand.pinned = true;   // AI 重排据此把置顶候选固定在最前面
                out.push(std::move(item));
            }
            slot.clear();
        }
        for (auto & item : others_) out.push(std::move(item));
        others_.clear();
        waiting_trailing_derived_ = false;
    }

    std::string ns_;
    std::map<std::string, std::vector<std::string>, std::less<>> pin_map_;
    std::string letter_only_;
    std::string preedit_buf_;
    std::string cached_raw_preedit_;
    std::string cached_preedit_compact_;
    const std::vector<std::string> * cached_texts_ = nullptr;
    bool has_cached_preedit_ = false;
    bool done_ = true;
    bool waiting_trailing_derived_ = false;
    size_t last_pinned_slot_ = 0;
    std::string last_pinned_base_;
    size_t pinned_count_ = 0;
    size_t target_count_ = 0;
    std::vector<std::vector<pipeline::Item>> pinned_;
    std::vector<uint8_t> has_primary_;
    std::vector<pipeline::Item> others_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_pin_cand_filter(std::string_view ns) {
    return std::make_unique<PinCandFilter>(ns);
}

}  // namespace suzu::addons
