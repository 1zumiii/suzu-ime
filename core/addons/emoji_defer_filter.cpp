// 移植自 suzu/rime-suzu lua/emoji_defer_filter.lua 与 emoji_custom.lua（GPL-3.0）
#include "addons/emoji_defer_filter.h"

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "addons/addon_util.h"
#include "logic/files.h"

namespace suzu::addons {
namespace {

struct Range {
    uint32_t lo;
    uint32_t hi;
};

// 116 段 Unicode Emoji=Yes && Emoji_Presentation=No（排除 ASCII 数字、#、*）
constexpr Range kTextDefault[] = {
    {0xA9, 0xA9},       {0xAE, 0xAE},       {0x203C, 0x203C},   {0x2049, 0x2049},   {0x2122, 0x2122},
    {0x2139, 0x2139},   {0x2194, 0x2199},   {0x21A9, 0x21AA},   {0x2328, 0x2328},   {0x23CF, 0x23CF},
    {0x23ED, 0x23EF},   {0x23F1, 0x23F2},   {0x23F8, 0x23FA},   {0x24C2, 0x24C2},   {0x25AA, 0x25AB},
    {0x25B6, 0x25B6},   {0x25C0, 0x25C0},   {0x25FB, 0x25FC},   {0x2600, 0x2604},   {0x260E, 0x260E},
    {0x2611, 0x2611},   {0x2618, 0x2618},   {0x261D, 0x261D},   {0x2620, 0x2620},   {0x2622, 0x2623},
    {0x2626, 0x2626},   {0x262A, 0x262A},   {0x262E, 0x262F},   {0x2638, 0x263A},   {0x2640, 0x2640},
    {0x2642, 0x2642},   {0x265F, 0x2660},   {0x2663, 0x2663},   {0x2665, 0x2666},   {0x2668, 0x2668},
    {0x267B, 0x267B},   {0x267E, 0x267E},   {0x2692, 0x2692},   {0x2694, 0x2697},   {0x2699, 0x2699},
    {0x269B, 0x269C},   {0x26A0, 0x26A0},   {0x26A7, 0x26A7},   {0x26B0, 0x26B1},   {0x26C8, 0x26C8},
    {0x26CF, 0x26CF},   {0x26D1, 0x26D1},   {0x26D3, 0x26D3},   {0x26E9, 0x26E9},   {0x26F0, 0x26F1},
    {0x26F4, 0x26F4},   {0x26F7, 0x26F9},   {0x2702, 0x2702},   {0x2708, 0x2709},   {0x270C, 0x270D},
    {0x270F, 0x270F},   {0x2712, 0x2712},   {0x2714, 0x2714},   {0x2716, 0x2716},   {0x271D, 0x271D},
    {0x2721, 0x2721},   {0x2733, 0x2734},   {0x2744, 0x2744},   {0x2747, 0x2747},   {0x2763, 0x2764},
    {0x27A1, 0x27A1},   {0x2934, 0x2935},   {0x2B05, 0x2B07},   {0x3030, 0x3030},   {0x303D, 0x303D},
    {0x3297, 0x3297},   {0x3299, 0x3299},   {0x1F170, 0x1F171}, {0x1F17E, 0x1F17F}, {0x1F202, 0x1F202},
    {0x1F237, 0x1F237}, {0x1F321, 0x1F321}, {0x1F324, 0x1F32C}, {0x1F336, 0x1F336}, {0x1F37D, 0x1F37D},
    {0x1F396, 0x1F397}, {0x1F399, 0x1F39B}, {0x1F39E, 0x1F39F}, {0x1F3CB, 0x1F3CE}, {0x1F3D4, 0x1F3DF},
    {0x1F3F3, 0x1F3F3}, {0x1F3F5, 0x1F3F5}, {0x1F3F7, 0x1F3F7}, {0x1F43F, 0x1F43F}, {0x1F441, 0x1F441},
    {0x1F4FD, 0x1F4FD}, {0x1F549, 0x1F54A}, {0x1F56F, 0x1F570}, {0x1F573, 0x1F579}, {0x1F587, 0x1F587},
    {0x1F58A, 0x1F58D}, {0x1F590, 0x1F590}, {0x1F5A5, 0x1F5A5}, {0x1F5A8, 0x1F5A8}, {0x1F5B1, 0x1F5B2},
    {0x1F5BC, 0x1F5BC}, {0x1F5C2, 0x1F5C4}, {0x1F5D1, 0x1F5D3}, {0x1F5DC, 0x1F5DE}, {0x1F5E1, 0x1F5E1},
    {0x1F5E3, 0x1F5E3}, {0x1F5E8, 0x1F5E8}, {0x1F5EF, 0x1F5EF}, {0x1F5F3, 0x1F5F3}, {0x1F5FA, 0x1F5FA},
    {0x1F6CB, 0x1F6CB}, {0x1F6CD, 0x1F6CF}, {0x1F6E0, 0x1F6E5}, {0x1F6E9, 0x1F6E9}, {0x1F6F0, 0x1F6F0},
    {0x1F6F3, 0x1F6F3},
};
constexpr size_t kTextDefaultCount = sizeof(kTextDefault) / sizeof(kTextDefault[0]);

constexpr std::string_view kKeycapMark = "\xe2\x83\xa3";  // U+20E3
constexpr std::string_view kVS16 = "\xef\xb8\x8f";        // U+FE0F

// 零分配单步 UTF-8 解码，返回消费字节数（0 表示非法）
size_t decode_one_utf8(std::string_view s, size_t pos, uint32_t & cp) {
    unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) {
        cp = b0;
        return 1;
    }
    if ((b0 & 0xE0) == 0xC0) {
        if (pos + 1 >= s.size()) return 0;
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        if ((b1 & 0xC0) != 0x80) return 0;
        cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
        return (cp >= 0x80) ? 2 : 0;
    }
    if ((b0 & 0xF0) == 0xE0) {
        if (pos + 2 >= s.size()) return 0;
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return 0;
        cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        return 3;
    }
    if ((b0 & 0xF8) == 0xF0) {
        if (pos + 3 >= s.size()) return 0;
        unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        unsigned char b3 = static_cast<unsigned char>(s[pos + 3]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return 0;
        cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
        if (cp < 0x10000 || cp > 0x10FFFF) return 0;
        return 4;
    }
    return 0;
}

bool is_text_default(uint32_t cp) {
    size_t lo = 0, hi = kTextDefaultCount;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (cp < kTextDefault[mid].lo) hi = mid;
        else if (cp > kTextDefault[mid].hi) lo = mid + 1;
        else return true;
    }
    return false;
}

bool is_emoji_text(std::string_view text) {
    if (text.empty()) return false;
    if (text.find(kKeycapMark) != std::string_view::npos) return true;
    size_t pos = 0;
    while (pos < text.size()) {
        uint32_t cp = 0;
        size_t len = decode_one_utf8(text, pos, cp);
        if (len == 0) return false;
        if ((cp >= 0x30 && cp <= 0x39) || (cp >= 0x41 && cp <= 0x5A) || (cp >= 0x61 && cp <= 0x7A) ||
            (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF) ||
            (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
            (cp >= 0x20000 && cp <= 0x2FFFF)) {
            return false;
        }
        pos += len;
    }
    return true;
}

void maybe_append_vs16(pipeline::Item & it) {
    uint32_t cp = 0;
    if (it.cand.text.empty()) return;
    size_t len = decode_one_utf8(it.cand.text, 0, cp);
    if (len == it.cand.text.size() && is_text_default(cp)) {
        it.cand.text += kVS16;
        it.cand.shadow = true;
    }
}

std::string_view strip_vs16(std::string_view s, std::string & buf) {
    if (s.find(kVS16) == std::string_view::npos) return s;
    buf.clear();
    size_t pos = 0;
    while (pos < s.size()) {
        size_t p = s.find(kVS16, pos);
        if (p == std::string_view::npos) {
            buf.append(s.data() + pos, s.size() - pos);
            break;
        }
        buf.append(s.data() + pos, p - pos);
        pos = p + kVS16.size();
    }
    return buf;
}

bool is_all_lower_ascii(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < 'a' || c > 'z') return false;
    }
    return true;
}

class EmojiDeferFilter final : public pipeline::Filter {
public:
    const char * name() const override { return "emoji_defer_filter"; }

    void configure(pipeline::ToolHost & host) override {
        auto & s = host.session();
        page_size_ = s.config().get_int("menu/page_size").value_or(5);
        if (page_size_ < 1) page_size_ = 5;
        // emoji 排在前几个文字候选之后（设置应用“输入功能”页可改）。默认一页，0 为不推迟
        defer_ = s.config().get_int("emoji_defer_filter/min_position").value_or(page_size_);
        if (defer_ < 0) defer_ = 0;
        // 词典里的 emoji 每次最多显示几个，0 为不限。自定义表情（emoji_custom.txt）不计入
        max_count_ = s.config().get_int("emoji_defer_filter/max_count").value_or(0);
        if (max_count_ < 0) max_count_ = 0;
        custom_path_ = s.user_dir().empty() ? std::string() : join_path(s.user_dir(), "emoji_custom.txt");
        refresh_custom(/*force=*/true);
        held_.reserve(static_cast<size_t>(cap()));
    }

    void reset(const pipeline::InputView & in) override {
        refresh_custom(/*force=*/false);
        held_.clear();
        shown_.clear();
        normal_ = 0;
        emoji_kept_ = 0;
        released_ = defer_ == 0;
        first_ = true;
        code_list_ = nullptr;
        if (custom_count_ > 0) {
            code_buf_.clear();
            for (char c : in.input) {
                if (c != ' ' && c != '\'') code_buf_.push_back(c);
            }
            auto it = by_code_.find(code_buf_);
            if (it != by_code_.end()) code_list_ = &it->second;
        }
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        bool emoji = (it.cand.type == "simplified") && is_emoji_text(it.cand.text);
        if (emoji) maybe_append_vs16(it);

        if (emoji && !shown_.empty()) {
            if (shown_.find(strip_vs16(it.cand.text, norm_buf_)) != shown_.end()) {
                return;
            }
        }
        // 名额在真正输出时才占：推迟中的 emoji 放行前可能因与自定义表情重复被去掉，不该先占名额
        if (emoji && full()) return;
        if (!released_ && emoji) {
            if (static_cast<int>(held_.size()) < cap()) {
                held_.push_back(std::move(it));
                return;
            }
            // 超出上限直接放行，保证有界
            ++emoji_kept_;
            out.push(std::move(it));
            return;
        }

        if (emoji) ++emoji_kept_;
        emit(std::move(it), out);
        ++normal_;
        if (!released_ && normal_ >= defer_) {
            release(out);
            released_ = true;
        }
    }

    void flush(pipeline::Sink & out) override {
        if (!held_.empty()) {
            release(out);
        }
        released_ = true;
    }

    int cap() const override { return 64; }

private:
    // 拼音键的映射类型为 emoji_custom_head（跟在首选后），词键的为 emoji_custom（跟在该词后）。
    // AI 重排（rerank_filter）不给它们打分，排完后按这个类型放回原位置
    void emit_custom_entry(const pipeline::Item & ref, const std::string & text, bool head, pipeline::Sink & out) {
        std::string_view key = strip_vs16(text, norm_buf_);
        if (shown_.find(key) != shown_.end()) return;
        shown_.emplace(key);

        pipeline::Item ci;
        ci.cand.type = head ? "emoji_custom_head" : "emoji_custom";
        ci.cand.start = ref.cand.start;
        ci.cand.end = ref.cand.end;
        ci.cand.text = text;
        ci.origin = pipeline::Origin::Tool;
        maybe_append_vs16(ci);
        out.push(std::move(ci));
    }

    void emit(pipeline::Item && it, pipeline::Sink & out) {
        if (custom_count_ == 0 || it.cand.type == "simplified") {
            out.push(std::move(it));
            return;
        }
        // 记录触发所需信息后再 move 出去
        const bool is_first = first_;
        first_ = false;
        auto word_it = by_word_.find(it.cand.text);
        const std::vector<std::string> * word_list = (word_it == by_word_.end()) ? nullptr : &word_it->second;
        if ((!is_first || !code_list_) && !word_list) {
            out.push(std::move(it));
            return;
        }
        pipeline::Item ref_meta;
        ref_meta.cand.start = it.cand.start;
        ref_meta.cand.end = it.cand.end;
        out.push(std::move(it));

        if (is_first && code_list_) {
            for (const auto & e : *code_list_) emit_custom_entry(ref_meta, e, true, out);
        }
        if (word_list) {
            for (const auto & e : *word_list) emit_custom_entry(ref_meta, e, false, out);
        }
    }

    void release(pipeline::Sink & out) {
        for (auto & e : held_) {
            if (full()) break;
            if (shown_.empty() || shown_.find(strip_vs16(e.cand.text, norm_buf_)) == shown_.end()) {
                ++emoji_kept_;
                out.push(std::move(e));
            }
        }
        held_.clear();
    }

    // Emoji 数量上限已满（0 为不限）
    bool full() const { return max_count_ > 0 && emoji_kept_ >= max_count_; }

    void refresh_custom(bool force) {
        if (custom_path_.empty()) {
            by_code_.clear();
            by_word_.clear();
            custom_count_ = 0;
            last_file_size_ = -1;
            return;
        }
        std::time_t now = std::time(nullptr);
        if (!force && last_checked_ != 0 && (now - last_checked_) < 3) return;
        last_checked_ = now;
        long long sz = logic::file_size(custom_path_);
        if (sz < 0) {
            by_code_.clear();
            by_word_.clear();
            custom_count_ = 0;
            last_file_size_ = -1;
            return;
        }
        std::error_code ec;
        const auto mtime = std::filesystem::last_write_time(std::filesystem::u8path(custom_path_), ec);
        if (!force && !ec && sz == last_file_size_ && mtime == last_mtime_) return;

        std::vector<std::string> lines;
        if (!logic::read_lines(custom_path_, lines)) return;

        by_code_.clear();
        by_word_.clear();
        custom_count_ = 0;
        last_file_size_ = sz;

        last_mtime_ = mtime;
        for (auto & line : lines) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            std::string_view key(line.data(), tab);
            while (!key.empty() && std::isspace(static_cast<unsigned char>(key.front()))) key.remove_prefix(1);
            while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.remove_suffix(1);
            if (key.empty()) continue;

            std::string_view rest(line.data() + tab + 1, line.size() - tab - 1);
            std::vector<std::string> vals;
            size_t pos = 0;
            while (pos < rest.size()) {
                while (pos < rest.size() && std::isspace(static_cast<unsigned char>(rest[pos]))) ++pos;
                size_t start = pos;
                while (pos < rest.size() && !std::isspace(static_cast<unsigned char>(rest[pos]))) ++pos;
                if (pos > start) vals.emplace_back(rest.substr(start, pos - start));
            }
            if (vals.empty()) continue;

            auto & target = is_all_lower_ascii(key) ? by_code_[std::string(key)] : by_word_[std::string(key)];
            target.insert(target.end(), vals.begin(), vals.end());
            ++custom_count_;
        }
    }

    int page_size_ = 5;
    int defer_ = 5;
    int max_count_ = 0;
    std::string custom_path_;
    std::time_t last_checked_ = 0;
    long long last_file_size_ = -1;
    std::filesystem::file_time_type last_mtime_{};
    int custom_count_ = 0;
    std::map<std::string, std::vector<std::string>, std::less<>> by_code_;
    std::map<std::string, std::vector<std::string>, std::less<>> by_word_;

    std::vector<pipeline::Item> held_;
    std::set<std::string, std::less<>> shown_;
    int normal_ = 0;
    int emoji_kept_ = 0;
    bool released_ = false;
    bool first_ = true;
    const std::vector<std::string> * code_list_ = nullptr;
    std::string code_buf_;
    std::string norm_buf_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_emoji_defer_filter() {
    return std::make_unique<EmojiDeferFilter>();
}

}  // namespace suzu::addons
