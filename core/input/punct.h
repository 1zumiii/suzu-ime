// 标点表与识别规则。表的内容来自方案配置，这里只定义含义。
#pragma once
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace suzu::input {

struct Punct {
    enum Kind { Commit, Pair, Choose } kind = Commit;   // 直接上屏；成对轮换（引号）；列出来选
    std::vector<std::string> text;
};
using PunctTable = std::map<char, Punct>;

struct PunctOptions {
    PunctTable half, full;
    std::string digit_separators;    // 数字后面的这些键先按原样暂存：接数字则原样上屏，再按一次或接拼音则恢复中文标点
};

// 网址、邮箱、计算式等：编码整段匹配某条规则时，其中的数字和符号属于编码，不选词也不当标点
class Recognizer {
public:
    // 写错的规则跳过
    void add(std::string tag, const std::string & pattern) {
        try {
            rules_.emplace_back(std::move(tag), std::regex(pattern, std::regex::ECMAScript | std::regex::optimize));
        } catch (const std::regex_error &) {
        }
    }
    // 匹配到末尾的第一条规则；没有时返回空串
    std::string match(const std::string & raw) const {
        for (const auto & [tag, re] : rules_) {
            std::smatch m;
            if (std::regex_search(raw, m, re) && static_cast<size_t>(m.position(0) + m.length(0)) == raw.size()) return tag;
        }
        return {};
    }

private:
    std::vector<std::pair<std::string, std::regex>> rules_;
};

}  // namespace suzu::input
