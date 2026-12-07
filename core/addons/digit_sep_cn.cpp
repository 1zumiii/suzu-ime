// 移植自 suzu/rime-suzu lua/digit_sep_cn.lua（GPL-3.0）
#include "addons/digit_sep_cn.h"

#include <string>
#include <string_view>

#include "addons/addon_util.h"

namespace suzu::addons {
namespace {

class DigitSepCnProcessor final : public pipeline::Processor {
public:
    const char * name() const override { return "digit_sep_cn"; }
    void configure(pipeline::ToolHost &) override {}

    pipeline::KeyResult process(const pipeline::KeyEvent & key, const pipeline::InputView & in,
                                pipeline::ToolHost & host) override {
        if (key.release()) return pipeline::KeyResult::Noop;
        if (key.mask & (kControlMask | kAltMask | kSuperMask)) return pipeline::KeyResult::Noop;
        if (key.keycode < 'a' || key.keycode > 'z') return pipeline::KeyResult::Noop;

        std::string_view cn_punct;
        if (in.input == ",") cn_punct = "，";
        else if (in.input == ".") cn_punct = "。";
        else if (in.input == ":") cn_punct = "：";
        else return pipeline::KeyResult::Noop;

        auto & s = host.session();
        if (s.get_option("ascii_mode")) return pipeline::KeyResult::Noop;
        // 需宿主标记当前组合首段具有 punct_number 标签（接口需求已提 ime-138）
        if (!s.get_option("punct_number")) return pipeline::KeyResult::Noop;

        host.commit_text(cn_punct);
        host.clear_composition();
        char letter = static_cast<char>(key.keycode);
        host.set_input(std::string_view(&letter, 1));
        return pipeline::KeyResult::Accepted;
    }
};

}  // namespace

std::unique_ptr<pipeline::Processor> make_digit_sep_cn() {
    return std::make_unique<DigitSepCnProcessor>();
}

}  // namespace suzu::addons
