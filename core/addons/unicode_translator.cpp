// 移植自 rime-ice lua/unicode.lua（GPL-3.0）
#include "addons/unicode_translator.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "logic/utf8.h"

namespace suzu::addons {
namespace {

inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

class UnicodeTranslator final : public pipeline::Translator {
public:
    const char * name() const override { return "unicode"; }

    void configure(pipeline::ToolHost & host) override {
        std::string pat = host.session().config().get_string("recognizer/patterns/unicode").value_or("UU");
        prefix_ = (pat.size() >= 2) ? pat[1] : 'U';
    }

    bool accepts(const pipeline::InputView & in) const override {
        std::string_view s = in.input;
        return s.size() >= 3 && s[0] == prefix_ && hex_val(s[1]) >= 0 && hex_val(s[2]) >= 0;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in)) return;
        std::string_view s = in.input;
        uint64_t code = 0;
        size_t hex_len = 0;
        for (size_t i = 1; i < s.size(); ++i) {
            int hv = hex_val(s[i]);
            if (hv < 0) break;
            ++hex_len;
            if (code <= 0x10FFFFu) code = (code << 4) | static_cast<uint64_t>(hv);
        }
        if (hex_len < 2) return;

        auto push = [&](std::string text, std::string comment) {
            pipeline::Item it;
            it.cand.type = "unicode";
            it.cand.start = 0;
            it.cand.end = s.size();
            it.cand.text = std::move(text);
            it.cand.comment = std::move(comment);
            it.origin = pipeline::Origin::Tool;
            out.push_back(std::move(it));
        };

        if (code > 0x10FFFFu) {
            push("数值超限！", "");
            return;
        }
        char cmt[32];
        uint32_t cp = static_cast<uint32_t>(code);
        std::snprintf(cmt, sizeof(cmt), "U%x", cp);
        push(logic::utf8_char(cp), cmt);
        if (cp < 0x10000u) {
            for (uint32_t i = 0; i < 16; ++i) {
                uint32_t next_cp = (cp << 4) | i;
                std::snprintf(cmt, sizeof(cmt), "U%x~%x", cp, i);
                push(logic::utf8_char(next_cp), cmt);
            }
        }
    }

private:
    char prefix_ = 'U';
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_unicode_translator() {
    return std::make_unique<UnicodeTranslator>();
}

}  // namespace suzu::addons
