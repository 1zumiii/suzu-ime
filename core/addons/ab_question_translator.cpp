// 正反问句翻译器（原 ab_question_translator.lua），复用 core/logic/ab_question.h。
#include "addons/ab_question_translator.h"

#include <memory>
#include <string>
#include <string_view>

#include "logic/ab_question.h"

namespace suzu::addons {
namespace {

class AbQuestionTranslator final : public pipeline::Translator {
public:
    const char * name() const override { return "ab_question_translator"; }

    void configure(pipeline::ToolHost & host) override {
        host_ = &host;
        impl_ = std::make_unique<logic::AbQuestion>(host.session());
        impl_->init();
    }

    bool accepts(const pipeline::InputView & in) const override {
        if (!impl_ || !host_) return false;
        std::string_view s = in.input;
        if (s.size() < 4 || s.size() > 30) return false;
        for (char c : s) {
            if (c < 'a' || c > 'z') return false;
        }
        return s.find("mei") != std::string_view::npos || s.find("bu") != std::string_view::npos;
    }

    int order() const override { return 1; }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in) || !host_->first_segment_has_tag("abc")) return;
        auto cands = impl_->translate(std::string(in.input), 0, in.input.size());
        for (auto & c : cands) {
            pipeline::Item item;
            item.origin = pipeline::Origin::Tool;
            item.cand = std::move(c);
            out.push_back(std::move(item));
        }
    }

private:
    pipeline::ToolHost * host_ = nullptr;
    std::unique_ptr<logic::AbQuestion> impl_;
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_ab_question_translator() {
    return std::make_unique<AbQuestionTranslator>();
}

}  // namespace suzu::addons
