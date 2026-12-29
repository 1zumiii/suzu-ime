// 语义替身：模型不认识的文字（英文词等），打分时换成意思相同、模型认识的说法，上屏的仍是原文。
// 与语言和用途无关：一份“原文 → 一个或多个替身”的表，加上把一条词边展开成若干条可打分词边的方法。
// 有多个替身时每个各成一条边，文字相同；束搜索按文字去重，只留分数最高的那个意思。
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace suzu {

struct LatticeWord;
class ModelBinding;

class StandIns {
public:
    // 每行“原文<Tab>替身|替身[<Tab>常用程度|常用程度]”，# 开头为注释。可多次调用，后读的覆盖同名的
    bool load(const std::string & path);
    void set(const std::string & surface, std::vector<std::string> meanings);
    const std::vector<std::string> * find(const std::string & surface) const;
    // 原文与各替身在日常文字里的频率之比（自然对数），与 find 的次序对应；没写时为 0
    double usage(const std::string & surface, size_t i) const;
    size_t size() const { return map_.size(); }
    const std::unordered_map<std::string, std::vector<std::string>> & entries() const { return map_; }

    // 把 w 按替身展开到 out：文字不变，词元换成替身的，先验分归零（分数全由模型给）。
    // 没有替身，或替身都含词表外的字时返回 false，out 不变
    bool expand(const LatticeWord & w, const ModelBinding & model, std::vector<LatticeWord> * out) const;

    // text 里的每一段拉丁字母都有模型可用的替身（至少有一段）：整句的分数与纯中文的可以直接比
    bool covers_latin(const std::string & text, const ModelBinding & model) const;

private:
    std::unordered_map<std::string, std::vector<std::string>> map_;
    std::unordered_map<std::string, std::vector<float>> usage_;
};

}  // namespace suzu
