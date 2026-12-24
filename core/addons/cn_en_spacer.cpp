// 移植自 suzu/rime-suzu lua/cn_en_spacer.lua（GPL-3.0）
#include "addons/cn_en_spacer.h"

#include <string>
#include <string_view>

namespace suzu::addons {
namespace {

inline bool is_ascii_alnum(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
inline bool is_ascii_punct(unsigned char c) {
    return (c >= 0x21 && c <= 0x2f) || (c >= 0x3a && c <= 0x40) ||
           (c >= 0x5b && c <= 0x60) || (c >= 0x7b && c <= 0x7e);
}
inline bool is_ascii_wp(unsigned char c) { return is_ascii_alnum(c) || is_ascii_punct(c); }
inline bool is_cjk_lead(unsigned char c) { return c >= 228 && c <= 233; }
inline bool is_utf8_cont(unsigned char c) { return c >= 128 && c <= 191; }

bool is_mixed(const std::string & s) {
    bool has_cn = false, has_alnum = false;
    for (unsigned char c : s) {
        if (is_cjk_lead(c)) has_cn = true;
        else if (is_ascii_alnum(c)) has_alnum = true;
        if (has_cn && has_alnum) return true;
    }
    return false;
}

class CnEnSpacerFilter final : public pipeline::Filter {
public:
    const char * name() const override { return "cn_en_spacer"; }
    void configure(pipeline::ToolHost &) override {}
    void reset(const pipeline::InputView &) override {}

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        const std::string & s = it.cand.text;
        // 工具排在 Rime 的 simplifier 之后：emoji 按原词查表（例如“开party”的 🥳 能查到），这里只给混排文字加空格
        if (!it.cand.verbatim && is_mixed(s)) {
            buf_.clear();
            buf_.reserve(s.size() + 8);
            // 线性单次扫描，严格等价于 Lua 两步 gsub:
            //   1) ([\228-\233][\128-\191]-)([%w%p]) -> %1 %2
            //   2) ([%w%p])([\228-\233][\128-\191]-) -> %1 %2
            bool prev_is_cn_chunk = false;
            bool prev_is_wp = false;
            size_t i = 0;
            while (i < s.size()) {
                unsigned char c = static_cast<unsigned char>(s[i]);
                if (is_cjk_lead(c)) {
                    if (prev_is_wp) buf_.push_back(' ');
                    buf_.push_back(s[i++]);
                    while (i < s.size() && is_utf8_cont(static_cast<unsigned char>(s[i]))) {
                        buf_.push_back(s[i++]);
                    }
                    prev_is_cn_chunk = true;
                    prev_is_wp = false;
                } else if (is_ascii_wp(c)) {
                    if (prev_is_cn_chunk) buf_.push_back(' ');
                    buf_.push_back(s[i++]);
                    prev_is_cn_chunk = false;
                    prev_is_wp = true;
                } else {
                    buf_.push_back(s[i++]);
                    prev_is_cn_chunk = false;
                    prev_is_wp = false;
                }
            }
            if (buf_ != s) {
                it.cand.text = buf_;
                it.cand.shadow = true;
            }
        }
        out.push(std::move(it));
    }

    void flush(pipeline::Sink &) override {}
    int cap() const override { return 0; }

private:
    std::string buf_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_cn_en_spacer() {
    return std::make_unique<CnEnSpacerFilter>();
}

}  // namespace suzu::addons
