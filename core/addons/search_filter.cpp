// 移植自 rime-radical-pinyin lua/search.lua（GPL-3.0）
#include "addons/search_filter.h"

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "logic/input_tools.h"
#include "logic/utf8.h"

namespace suzu::addons {
namespace {

// 返回前两个 UTF-8 字符及总字符数是否大于 1（零 vector 分配）
struct HeadChars {
    std::string_view first;
    std::string_view second;
    bool multi = false;
};

size_t utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

HeadChars split_head_chars(std::string_view s) {
    HeadChars r;
    if (s.empty()) return r;
    size_t l1 = utf8_char_len(static_cast<unsigned char>(s[0]));
    if (l1 > s.size()) l1 = s.size();
    r.first = s.substr(0, l1);
    if (l1 < s.size()) {
        r.multi = true;
        size_t l2 = utf8_char_len(static_cast<unsigned char>(s[l1]));
        if (l1 + l2 > s.size()) l2 = s.size() - l1;
        r.second = s.substr(l1, l2);
    }
    return r;
}

bool wildcard_match(std::string_view text, std::string_view pattern, char wildcard, bool global_match) {
    if (pattern.empty()) return true;
    auto match_from = [&](size_t ti, size_t pi, auto & self) -> bool {
        while (pi < pattern.size()) {
            if (wildcard != 0 && pattern[pi] == wildcard) {
                while (pi < pattern.size() && pattern[pi] == wildcard) ++pi;
                if (pi == pattern.size()) return true;
                for (size_t k = ti; k <= text.size(); ++k) {
                    if (self(k, pi, self)) return true;
                }
                return false;
            }
            if (ti >= text.size() || text[ti] != pattern[pi]) return false;
            ++ti;
            ++pi;
        }
        return true;  // 前缀匹配即可（原版 '^' .. s）
    };

    if (!global_match) return match_from(0, 0, match_from);
    for (size_t start = 0; start <= text.size(); ++start) {
        if (match_from(start, 0, match_from)) return true;
    }
    return false;
}

class SearchFilter final : public pipeline::Filter {
public:
    explicit SearchFilter(std::string_view ns) : ns_(ns) {}

    const char * name() const override { return "search"; }

    void configure(pipeline::ToolHost & host) override {
        host_ = &host;
        auto & cfg = host.session().config();
        const std::string cfg_ns = "search";
        enabled_ = logic::tools::on(cfg, logic::tools::kPartsFilter);

        schema_name_.clear();
        if (!ns_.empty() && ns_[0] != '*') {
            schema_name_ = ns_;
        } else {
            schema_name_ = cfg.get_string(cfg_ns + "/schema").value_or("");
        }
        if (schema_name_ == "false" || schema_name_ == "0") schema_name_.clear();
        use_schema_ = !schema_name_.empty();
        search_limit_ = cfg.get_int(cfg_ns + "/schema_search_limit").value_or(2000);
        if (search_limit_ <= 0) search_limit_ = 2000;

        dbs_ = cfg.get_list(cfg_ns + "/db");
        use_reverse_ = !dbs_.empty();
        std::string wc = cfg.get_string(cfg_ns + "/wildcard").value_or("*");
        wildcard_ = wc.empty() ? '*' : wc[0];

        show_other_cands_ = cfg.get_bool(cfg_ns + "/show_other_cands").value_or(false);
        search_key_ = cfg.get_string("key_binder/search")
                          .value_or(cfg.get_string(cfg_ns + "/key").value_or("`"));
        if (search_key_.empty()) search_key_ = "`";

        tags_ = cfg.get_list(cfg_ns + "/tags");
        if (tags_.empty()) tags_.push_back("abc");
    }

    bool active(const pipeline::InputView & in) override {
        if (!enabled_ || !host_ || (!use_schema_ && !use_reverse_) || search_key_.empty()) return false;
        auto pos = in.input.find(search_key_);
        if (pos == std::string_view::npos || pos == 0) return false;
        if (pos + search_key_.size() >= in.input.size()) return false;
        for (const auto & tag : tags_) {
            if (host_->first_segment_has_tag(tag)) return true;
        }
        return false;
    }

    void reset(const pipeline::InputView & in) override {
        dict_table_.clear();
        long_word_cands_.clear();
        other_cands_.clear();
        fuma1_.clear();
        fuma2_.clear();
        single_char_first_ = host_ && host_->session().get_option("search_single_char");

        auto pos = in.input.find(search_key_);
        if (pos == std::string_view::npos) return;
        std::string_view fuma = in.input.substr(pos + search_key_.size());

        if (use_schema_ && host_) {
            auto texts = host_->session().dict_lookup_texts(schema_name_, std::string(fuma), search_limit_);
            dict_table_.reserve(texts.size() * 2 + 1);
            for (auto & t : texts) dict_table_.insert(std::move(t));
        }

        auto pos2 = fuma.find(search_key_);
        if (pos2 != std::string_view::npos) {
            fuma1_.assign(fuma.substr(0, pos2));
            fuma2_.assign(fuma.substr(pos2 + search_key_.size()));
        } else {
            fuma1_.assign(fuma);
        }
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (it.cand.type == "sentence") return;

        const std::string & cand_text = it.base_text();
        HeadChars hc = split_head_chars(cand_text);
        if (hc.first.empty()) return;

        bool matched = false;
        if (!fuma2_.empty() && use_reverse_ && !use_schema_) {
            if (reverse_match(hc.first, fuma1_, false) &&
                ((!hc.second.empty() && reverse_match(hc.second, fuma2_, false)) ||
                 reverse_match(hc.first, fuma2_, true))) {
                matched = true;
            }
        } else {
            if (use_reverse_ && reverse_match(hc.first, fuma1_, false)) {
                matched = true;
            } else if (use_schema_ && dict_table_.find(std::string(hc.first)) != dict_table_.end()) {
                matched = true;
            }
        }

        if (matched) {
            if (single_char_first_ && hc.multi) {
                long_word_cands_.push_back(std::move(it));
            } else {
                out.push(std::move(it));
            }
        } else if (show_other_cands_ && other_cands_.size() < 200) {
            other_cands_.push_back(std::move(it));
        }
    }

    void flush(pipeline::Sink & out) override {
        for (auto & c : long_word_cands_) out.push(std::move(c));
        long_word_cands_.clear();
        if (show_other_cands_) {
            for (auto & c : other_cands_) out.push(std::move(c));
        }
        other_cands_.clear();
    }

    int cap() const override { return 64; }

private:
    bool reverse_match(std::string_view ch, std::string_view pat, bool global_match) {
        if (!host_ || dbs_.empty()) return false;
        std::string key(ch);
        for (const auto & db : dbs_) {
            auto code = host_->session().reverse_lookup(db, key);
            if (!code || code->empty()) continue;
            size_t i = 0;
            while (i < code->size()) {
                while (i < code->size() && static_cast<unsigned char>((*code)[i]) <= ' ') ++i;
                size_t j = i;
                while (j < code->size() && static_cast<unsigned char>((*code)[j]) > ' ') ++j;
                if (j > i) {
                    std::string_view part(code->data() + i, j - i);
                    if (wildcard_match(part, pat, wildcard_, global_match)) return true;
                }
                i = j;
            }
        }
        return false;
    }

    std::string ns_;
    bool enabled_ = true;
    pipeline::ToolHost * host_ = nullptr;
    std::string schema_name_;
    bool use_schema_ = false;
    int search_limit_ = 2000;
    std::vector<std::string> dbs_;
    bool use_reverse_ = false;
    char wildcard_ = '*';
    bool show_other_cands_ = false;
    std::string search_key_ = "`";
    std::vector<std::string> tags_;

    bool single_char_first_ = false;
    std::string fuma1_;
    std::string fuma2_;
    std::unordered_set<std::string> dict_table_;
    std::vector<pipeline::Item> long_word_cands_;
    std::vector<pipeline::Item> other_cands_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_search_filter(std::string_view ns) {
    return std::make_unique<SearchFilter>(ns);
}

}  // namespace suzu::addons
