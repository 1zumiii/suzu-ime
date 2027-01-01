// 语音纠错用的拼音词典：词 → 读音与词频，读音 → 词。
// 由方案自带的词典（8105、base、ext）编成一个文件，之后只做内存映射，不占常驻内存
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "infer/native/mapped_file.h"

namespace suzu::voice {

using Syllable = uint16_t;
constexpr Syllable kNoSyllable = 0xFFFF;

class PinyinDict {
public:
    static constexpr int kMaxWord = 7;    // 切分用到的最长的词
    static constexpr int kMaxSpan = 5;    // 按读音查的最长的词
    static constexpr int kPerKey = 20;    // 每个读音最多留几个词

    // cache 不存在或与词典不符时重新编译。词典一个也读不到时失败
    bool load(const std::vector<std::string> & sources, const std::string & cache, std::string * err);

    // 文字的读音，按词频最大的切分取。词典里没有的字为 kNoSyllable
    std::vector<Syllable> read(const std::u32string & text) const;

    // 一个字的常用读音
    std::pair<const Syllable *, const Syllable *> char_readings(char32_t c) const;

    // 读音相近的音节，按距离从近到远：常见的混淆为 1，声母或韵母不同各加 3，最多到 4
    struct Near {
        int distance;
        Syllable syllable;
    };
    const std::vector<Near> & near(Syllable s) const { return near_[s]; }

    struct Entry {
        uint32_t word;
        uint32_t freq;
    };
    static uint64_t key(const Syllable * s, int n);
    std::pair<const Entry *, const Entry *> words(uint64_t key) const;
    std::u32string word(uint32_t index) const;

    // 两个字读音的距离（0～6），不相近或查不到为 9
    int char_distance(char32_t a, char32_t b) const;

private:
    bool build(const std::vector<std::string> & sources, const std::string & cache, uint64_t stamp, std::string * err) const;
    bool open(const std::string & cache, uint64_t stamp);
    int find(const char16_t * text, int n) const;   // 词的编号，没有返回 -1

    nn::MappedFile map_;
    double log_total_ = 0;
    uint32_t n_keys_ = 0;
    const uint32_t * first_ = nullptr;      // 首字 → 词的编号范围
    const uint32_t * text_at_ = nullptr;    // 词 → 文字与读音的起点
    const uint32_t * freq_ = nullptr;
    const char16_t * text_ = nullptr;
    const Syllable * sound_ = nullptr;
    const uint32_t * char_at_ = nullptr;    // 字 → 常用读音的起点
    const Syllable * char_sound_ = nullptr;
    const uint64_t * keys_ = nullptr;
    const uint32_t * key_at_ = nullptr;
    const Entry * entries_ = nullptr;
    std::vector<std::vector<Near>> near_;
};

}  // namespace suzu::voice
