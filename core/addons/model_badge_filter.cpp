// 移植自 suzu/rime-suzu lua/model_badge_filter.lua（GPL-3.0）
#include "addons/model_badge_filter.h"

#include <string>
#include <string_view>

#include "addons/addon_util.h"
#include "logic/files.h"

namespace suzu::addons {
namespace {

class ModelBadgeFilter final : public pipeline::Filter {
public:
    explicit ModelBadgeFilter(std::string_view ns) : ns_(ns.empty() ? "model_badge_filter" : ns) {}
    const char * name() const override { return "model_badge_filter"; }

    void configure(pipeline::ToolHost & host) override {
        auto & s = host.session();
        auto & cfg = s.config();
        badge_ = cfg.get_string(ns_ + "/badge").value_or("❖");
        std::string gram = cfg.get_string(ns_ + "/gram").value_or("wanxiang-lts-zh-hans.gram");
        std::string ud = s.user_dir();
        enabled_ = !ud.empty() && logic::file_exists(join_path(ud, gram));
    }

    bool active(const pipeline::InputView &) override { return enabled_; }
    void reset(const pipeline::InputView &) override {}

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (enabled_ && it.cand.type == "sentence") {
            it.cand.comment += badge_;
        }
        out.push(std::move(it));
    }

    void flush(pipeline::Sink &) override {}
    int cap() const override { return 0; }

private:
    std::string ns_;
    std::string badge_ = "❖";
    bool enabled_ = false;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_model_badge_filter(std::string_view ns) {
    return std::make_unique<ModelBadgeFilter>(ns);
}

}  // namespace suzu::addons
