// 语音识别文字的处理：比较用的归一化、对齐，以及把改动落实到原文上。都按 Unicode 码位计
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace suzu::voice {

std::u32string decode(const std::string & utf8);
std::string encode(const std::u32string & s);

inline bool is_han(char32_t c) { return c >= 0x4E00 && c <= 0x9FFF; }

// 只留下要比较的字：数字读成汉字，去掉标点与语气词，字母小写
std::u32string normalize(const std::u32string & s);

// 归一化后的一个字，以及它在原文里的起止。数字、英文等不许改动的为 frozen
struct Unit {
    char32_t c;
    int from, to;
    bool frozen;
};
std::vector<Unit> split_units(const std::u32string & raw);

// 把 [from, to) 换成 text
struct Op {
    int from, to;
    std::u32string text;
    bool operator==(const Op & o) const { return from == o.from && to == o.to && text == o.text; }
};

// a → b 的编辑段。substitution 给出两个不同的字互相替换的代价（增删一个字的代价为 1）
std::vector<Op> align(const std::u32string & a, const std::u32string & b,
                      const std::function<double(char32_t, char32_t)> & substitution);

// 把编辑段落实到原文上，标点、语气词留在原处
std::u32string patch(const std::u32string & raw, const std::vector<Unit> & units, const std::vector<Op> & ops);

// 去掉紧挨着的重复（1～4 字），口吃与重复不影响语言模型的判断
std::u32string collapse(std::u32string s);

int distance(const std::u32string & a, const std::u32string & b);

}  // namespace suzu::voice
