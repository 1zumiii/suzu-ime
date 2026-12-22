#include "pipeline/recent_filter.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "logic/runtime_overrides.h"

namespace suzu::pipeline {

using logic::Cand;

logic::RecentConfig read_recent_config(const logic::ConfigReader & sc) {
    const std::string ns = "recent_boost_filter";
    logic::RecentConfig cfg;
    cfg.window_sec = static_cast<int64_t>(sc.get_int(ns + "/window_hours").value_or(72)) * 3600;
    // 首位留给词库和 AI 排序：选错的词逃过撤回后若能排首位，按空格又会上屏，越用越靠前。旧设置里的 1 当 2 用
    cfg.idx = std::max(2, sc.get_int(ns + "/idx").value_or(2));
    cfg.max_boost = sc.get_int(ns + "/max_boost").value_or(2);
    cfg.scan = sc.get_int(ns + "/scan").value_or(40);
    cfg.min_count = sc.get_int(ns + "/min_count").value_or(1);
    cfg.max_records = sc.get_int(ns + "/max_records").value_or(3000);
    cfg.unified = sc.get_string("llm_rerank/ranker").value_or("") == "unified";
    cfg.pairs = sc.get_bool(ns + "/pairs").value_or(true);
    cfg.min_pair = sc.get_double(ns + "/min_pair").value_or(1.5);
    return cfg;
}

namespace {

bool plain_pinyin(const std::string & s) {   // Lua 的 code:match("^[a-z' ]+$")
    if (s.empty()) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || c == '\'' || c == ' ')) return false;
    return true;
}

class RecentFilter final : public Filter {
public:
    RecentFilter(logic::SessionHost & host, logic::SessionState & st, logic::RecentWords & rw) : host_(host), st_(st), rw_(rw) {}
    const char * name() const override { return "recent"; }
    void configure(ToolHost &) override { refresh(); }
    bool active(const InputView & in) override { return plain_pinyin(std::string(in.input)); }
    void reset(const InputView & in) override {
        refresh();
        input_.assign(in.input.data(), in.input.size());
        scan_ = std::max(1, rw_.config().scan);
        buf_.clear();
        flushed_ = false;
    }
    void push(Item && it, Sink & out) override {
        if (flushed_) {
            out.push(std::move(it));
            return;
        }
        buf_.push_back(std::move(it));
        if (static_cast<int>(buf_.size()) >= scan_) emit(out);
    }
    void flush(Sink & out) override {
        if (!flushed_) emit(out);
    }
    int cap() const override { return std::max(1, rw_.config().scan); }

private:
    void refresh() {
        logic::Shared & sh = logic::shared();
        const uint64_t ver = sh.overrides.refresh(host_.user_dir());
        if (ver_ && ver == *ver_) return;
        logic::OverlayConfigReader overlay(host_.config(), sh.overrides.snapshot());
        rw_.update_config(read_recent_config(overlay));
        ver_ = ver;
    }
    void emit(Sink & out) {
        flushed_ = true;
        if (buf_.empty()) return;
        std::vector<Cand> fields;
        fields.reserve(buf_.size());
        for (const auto & it : buf_) {
            Cand f;
            f.text = it.cand.text;
            f.type = it.cand.type;
            f.start = it.cand.start;
            f.end = it.cand.end;
            fields.push_back(std::move(f));
        }
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        logic::PersonalSwitches sw;
        sw.recent_off = host_.get_option("suzu_recent_off");
        sw.pairs_off = host_.get_option("suzu_pairs_off");
        sw.corr_off = host_.get_option("suzu_corr_off");
        logic::RankHints hints;
        std::vector<int> order;
        if (rw_.filter(input_, fields, sw, hints, order)) {
            hints.valid = true;
            st_.rank_hints = std::move(hints);
            for (int i : order)
                if (i >= 0 && static_cast<size_t>(i) < buf_.size()) out.push(std::move(buf_[static_cast<size_t>(i)]));
        } else {
            for (auto & it : buf_) out.push(std::move(it));
        }
        buf_.clear();
    }

    logic::SessionHost & host_;
    logic::SessionState & st_;
    logic::RecentWords & rw_;
    std::optional<uint64_t> ver_;
    std::string input_;
    int scan_ = 40;
    std::vector<Item> buf_;
    bool flushed_ = false;
};

}  // namespace

std::unique_ptr<Filter> make_recent_filter(logic::SessionHost & host, logic::SessionState & st, logic::RecentWords & rw) {
    return std::make_unique<RecentFilter>(host, st, rw);
}

}  // namespace suzu::pipeline
