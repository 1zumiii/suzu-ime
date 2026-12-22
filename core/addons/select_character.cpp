// 移植自 rime-ice lua/select_character.lua（GPL-3.0）
#include "addons/select_character.h"

#include <string>
#include <string_view>

#include "addons/addon_util.h"
#include "logic/utf8.h"

namespace suzu::addons {
namespace {

std::string first_utf8_char(std::string_view s) {
    if (s.empty()) return {};
    auto chars = logic::utf8_chars(s);
    if (!chars.empty()) return chars.front();
    return std::string(s.substr(0, 1));
}

std::string last_utf8_char(std::string_view s) {
    if (s.empty()) return {};
    auto chars = logic::utf8_chars(s);
    if (!chars.empty()) return chars.back();
    return std::string(s.substr(s.size() - 1));
}

class SelectCharacterProcessor final : public pipeline::Processor {
public:
    const char * name() const override { return "select_character"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        first_key_ = parse_key_spec(cfg.get_string("key_binder/select_first_character").value_or(""));
        last_key_ = parse_key_spec(cfg.get_string("key_binder/select_last_character").value_or(""));
    }

    pipeline::KeyResult process(const pipeline::KeyEvent & key, const pipeline::InputView & in,
                                pipeline::ToolHost & host) override {
        if (key.release()) return pipeline::KeyResult::Noop;
        if (!first_key_.valid && !last_key_.valid) return pipeline::KeyResult::Noop;

        const pipeline::Item * hl = host.highlighted();
        if (in.input.empty() && !hl) return pipeline::KeyResult::Noop;

        bool pick_first = first_key_.matches(key);
        bool pick_last = !pick_first && last_key_.matches(key);
        if (!pick_first && !pick_last) return pipeline::KeyResult::Noop;

        std::string selected = hl ? hl->cand.text : std::string(in.input);
        if (selected.empty()) return pipeline::KeyResult::Noop;

        std::string chosen = pick_first ? first_utf8_char(selected) : last_utf8_char(selected);
        std::string commit = host.session().commit_text().value_or(selected);

        std::string part1, part2;
        auto pos = commit.find(selected);
        if (pos != std::string::npos) {
            part1 = commit.substr(0, pos) + chosen;
            part2 = commit.substr(pos + selected.size());
        } else {
            part1 = chosen;
        }

        host.commit_text(part1);
        host.clear_composition();
        if (!part2.empty()) {
            host.set_input(part2);
        }
        return pipeline::KeyResult::Accepted;
    }

    void keys(bool, std::vector<pipeline::KeyEvent> & out) const override {
        for (const KeySpec * k : {&first_key_, &last_key_}) if (k->valid) out.push_back({k->keycode, k->mask});
    }

private:
    KeySpec first_key_;
    KeySpec last_key_;
};

}  // namespace

std::unique_ptr<pipeline::Processor> make_select_character() {
    return std::make_unique<SelectCharacterProcessor>();
}

}  // namespace suzu::addons
