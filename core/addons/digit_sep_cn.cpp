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

        int punct = 0;
        if (in.input == ",") punct = ',';
        else if (in.input == ".") punct = '.';
        else if (in.input == ":") punct = ':';
        else return pipeline::KeyResult::Noop;

        if (host.session().get_option("ascii_mode")) return pipeline::KeyResult::Noop;
        // 暂存后 librime 会把组合 Forward 一步，末尾多一个空段，所以看第一段（与 librime 的 is_after_digit_separator 一致）
        if (!host.first_segment_has_tag("punct_number")) return pipeline::KeyResult::Noop;

        // 同一个键再按一次：恢复中文映射并确认；再把字母本身送进按键流程，与手动按两次再打拼音相同
        host.send_key(punct, 0);
        host.send_key(key.keycode, key.mask);
        return pipeline::KeyResult::Accepted;
    }
};

}  // namespace

std::unique_ptr<pipeline::Processor> make_digit_sep_cn() {
    return std::make_unique<DigitSepCnProcessor>();
}

}  // namespace suzu::addons
