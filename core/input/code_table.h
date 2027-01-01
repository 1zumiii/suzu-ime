// 码表方案（五笔、仓颉、郑码……）：按编码直接查字词。各方案只有数据不同，这里不认识任何一种具体的方案。
// 规则的含义与 Rime 方案里同名的设置一致，从方案文件读取见 session/code_schemes.h。
#pragma once
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "input/text_table.h"

namespace suzu::input {

struct CodeRules {
    enum class Clear { Never, Auto, Next, Full };   // 空码时丢掉编码：不丢、立即、再按一键时、打满后再按一键时
    std::string keys = "abcdefghijklmnopqrstuvwxyz";   // 编码用到的键
    std::string initials;                     // 能作第一码的键，空为全部
    char pinyin_key = 0;                      // 先按它，接着打的是拼音；0 为没有
    size_t max_code = 0;                      // 最长几码，0 为不限。打满后再按一键，先上屏选中的字（顶字）
    bool auto_select = false;                 // 只有一个候选时自动上屏
    std::optional<std::regex> auto_pattern;   // 自动上屏限于这样的编码；没有时须打满
    Clear clear = Clear::Never;
    bool completion = true;                   // 列出还没打完的字词
};

class CodeTable {
public:
    // words：编码 → 字词；codes：字词 → 编码，短的在前
    CodeTable(CodeRules rules, std::shared_ptr<const TextTable> words, std::shared_ptr<const TextTable> codes)
        : rules_(std::move(rules)), words_(std::move(words)), codes_(std::move(codes)) {}

    const CodeRules & rules() const { return rules_; }
    bool is_key(char c) const { return rules_.keys.find(c) != std::string::npos; }
    bool starts(char c) const { return is_key(c) && (rules_.initials.empty() || rules_.initials.find(c) != std::string::npos); }
    bool covers(std::string_view code) const {   // 全由编码键组成。引导拼音的键单独按下、还没接字母时也算
        for (char c : code) if (!is_key(c) && c != rules_.pinyin_key) return false;
        return !code.empty();
    }
    bool full(std::string_view code) const { return rules_.max_code && code.size() >= rules_.max_code; }
    bool selects(const std::string & code) const {   // 编码是这样、候选又唯一时，该不该自动上屏
        if (!rules_.auto_select) return false;
        return rules_.auto_pattern ? std::regex_match(code, *rules_.auto_pattern) : !rules_.max_code || full(code);
    }

    struct Hit { std::string text, rest; };      // rest：还差哪几码，正好打完的为空
    std::vector<Hit> lookup(const std::string & code) const;   // 正好打完的在前；没打完的先看还差几码，再看词频。文字不重复
    std::string hint(std::string_view text) const;             // 反查编码：最短与最长的各一个；表里没有时为空

private:
    CodeRules rules_;
    std::shared_ptr<const TextTable> words_, codes_;
};

}  // namespace suzu::input
