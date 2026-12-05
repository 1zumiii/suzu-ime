// 中英混输候选的预编辑文字：把输入串按候选切开，拼音按音节、英文按单词，用空格隔开（如 ge bi Codex xiu hao le）。
// 汉字的读音取自方案词典的反查库，多音字逐个尝试；对不上全拼时允许简拼（声母，含 zh、ch、sh）。
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace suzu::logic {

// readings(字) 返回小写读音（ü 写作 u），没有时返回空。整串对不上时返回空（调用方保持原样）
std::optional<std::string> mixed_preedit(
    const std::string & input, const std::string & text,
    const std::function<std::optional<std::vector<std::string>>(const std::string &)> & readings);

}  // namespace suzu::logic
