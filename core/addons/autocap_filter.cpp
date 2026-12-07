// 移植自 rime-ice lua/autocap_filter.lua（GPL-3.0）
#include "addons/autocap_filter.h"

#include <cctype>
#include <string>
#include <string_view>

namespace suzu::addons {
namespace {

inline bool is_ascii_upper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
inline bool is_ascii_lower(unsigned char c) { return c >= 'a' && c <= 'z'; }
inline bool is_ascii_alpha(unsigned char c) { return is_ascii_upper(c) || is_ascii_lower(c); }
inline bool is_ascii_alnum(unsigned char c) { return is_ascii_alpha(c) || (c >= '0' && c <= '9'); }
inline bool is_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}
inline bool is_ascii_punct(unsigned char c) {
    return (c >= 0x21 && c <= 0x2f) || (c >= 0x3a && c <= 0x40) ||
           (c >= 0x5b && c <= 0x60) || (c >= 0x7b && c <= 0x7e);
}
inline char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
inline char to_upper_ascii(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

class AutocapFilter final : public pipeline::Filter {
public:
    const char * name() const override { return "autocap_filter"; }
    void configure(pipeline::ToolHost &) override {}

    bool active(const pipeline::InputView & in) override {
        std::string_view code = in.input;
        if (code.size() <= 1) return false;
        unsigned char c0 = static_cast<unsigned char>(code[0]);
        return is_ascii_upper(c0);
    }

    void reset(const pipeline::InputView & in) override {
        code_ = in.input;
        mode_ = Mode::None;
        if (code_.size() > 1) {
            unsigned char c0 = static_cast<unsigned char>(code_[0]);
            unsigned char c1 = static_cast<unsigned char>(code_[1]);
            if (is_ascii_upper(c0)) {
                mode_ = is_ascii_upper(c1) ? Mode::AllUpper : Mode::FirstUpper;
            }
        }
        pure_code_lower_.clear();
        if (mode_ != Mode::None) {
            pure_code_lower_.reserve(code_.size());
            for (char ch : code_) {
                unsigned char uc = static_cast<unsigned char>(ch);
                if (!is_ascii_space(uc) && !is_ascii_punct(uc)) {
                    pure_code_lower_.push_back(to_lower_ascii(ch));
                }
            }
        }
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (mode_ == Mode::None || it.origin == pipeline::Origin::Derived) {
            out.push(std::move(it));
            return;
        }
        const std::string & text = it.cand.text;
        pure_text_.clear();
        pure_text_.reserve(text.size());
        for (char ch : text) {
            unsigned char uc = static_cast<unsigned char>(ch);
            // 含空白或非 ASCII 字母/数字/标点字符：不转换
            if (is_ascii_space(uc)) {
                out.push(std::move(it));
                return;
            }
            if (is_ascii_alnum(uc)) {
                pure_text_.push_back(ch);
            } else if (!is_ascii_punct(uc)) {
                out.push(std::move(it));
                return;
            }
        }
        // pureText 以 code 开头：已匹配，不转换
        if (pure_text_.size() >= code_.size() &&
            std::string_view(pure_text_).compare(0, code_.size(), code_) == 0) {
            out.push(std::move(it));
            return;
        }
        // 非 completion 且忽略大小写不等（如 PS -> Photoshop）：不转换
        if (it.cand.type != "completion") {
            if (pure_text_.size() != pure_code_lower_.size()) {
                out.push(std::move(it));
                return;
            }
            for (size_t i = 0; i < pure_text_.size(); ++i) {
                if (to_lower_ascii(pure_text_[i]) != pure_code_lower_[i]) {
                    out.push(std::move(it));
                    return;
                }
            }
        }
        if (mode_ == Mode::AllUpper) {
            for (char & ch : it.cand.text) ch = to_upper_ascii(ch);
        } else if (mode_ == Mode::FirstUpper && !it.cand.text.empty()) {
            if (is_ascii_alpha(static_cast<unsigned char>(it.cand.text[0]))) {
                it.cand.text[0] = to_upper_ascii(it.cand.text[0]);
            }
        }
        // 与 Lua 的 Candidate(type, 0, #code, text, comment) 相同：新造的候选，没有 preedit 与 quality，Rime 不学这个词
        it.cand.start = 0;
        it.cand.end = code_.size();
        it.cand.src = -1;
        it.cand.preedit.clear();
        it.cand.quality = 0;
        it.cand.shadow = false;
        out.push(std::move(it));
    }

    void flush(pipeline::Sink &) override {}
    int cap() const override { return 0; }

private:
    enum class Mode : uint8_t { None, FirstUpper, AllUpper };
    std::string_view code_;
    Mode mode_ = Mode::None;
    std::string pure_code_lower_;
    std::string pure_text_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_autocap_filter() {
    return std::make_unique<AutocapFilter>();
}

}  // namespace suzu::addons
