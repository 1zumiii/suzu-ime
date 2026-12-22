// 系统词典的只读索引：按读音逐个音节查词。编译、映射与缓存见 section_file.h
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "input/section_file.h"

namespace suzu::input {

class WordIndex {
public:
    struct Range {                  // 读音以某几个音节开头的全部词组
        uint32_t begin = 0, end = 0;
        uint8_t depth = 0;          // 已定的音节数
        bool empty() const { return begin == end; }
    };
    struct WordRange { uint32_t begin = 0, count = 0; };   // 同音词，按词频降序，不截断

    // 从词典文件（词\t读音[\t词频]）编译，结果留在内存里。读不到的文件跳过，一个词都没有时返回空
    static std::shared_ptr<const WordIndex> build(const std::vector<std::string> & files, std::string * err);
    // 映射编译好的文件
    static std::shared_ptr<const WordIndex> open(const std::string & path, std::string * err);
    // 平时用这个：cache_dir 里有对得上的编译结果就映射，没有就编译、写入并映射。写不了时用内存里的那份
    static std::shared_ptr<const WordIndex> load(const std::vector<std::string> & files, const std::string & cache_dir, std::string * err);
    ~WordIndex();

    bool write(const std::string & path) const { return file_->write(path); }
    bool mapped() const { return file_->mapped(); }
    size_t bytes() const { return file_->bytes(); }

    size_t syllable_count() const { return syllables_.size(); }
    const std::string & syllable(uint16_t id) const {                // 没有这个编号时为空
        static const std::string none;
        return id < syllables_.size() ? syllables_[id] : none;
    }
    int syllable_id(const std::string & s) const {                 // 没有这个音节时为 -1
        const auto it = syllable_id_.find(s);
        return it == syllable_id_.end() ? -1 : it->second;
    }
    size_t code_count() const { return n_groups_; }
    size_t word_count() const { return n_words_; }

    Range all_codes() const { return {0, n_groups_, 0}; }
    Range descend(Range r, uint16_t syl) const;                    // 再接一个音节；没有词以此开头时为空
    // 已定两个以上音节、剩下的词组不多时，一次给出后面都接哪些音节，免得对每个音节各查一遍。其余情况返回 false
    using SyllableSet = std::array<uint64_t, 16>;                  // 按编号一位一个
    bool next_syllables(Range r, SyllableSet * out) const;
    WordRange words(Range r) const;                                // 读音恰好等于已定音节的词
    std::string word_text(uint32_t w) const;
    int32_t word_freq(uint32_t w) const { return w < n_words_ ? freq_[w] : 0; }
    // 读音以已定音节开头的全部词：f(读音, 词)
    template <class F>
    void each_word(Range r, F && f) const {
        std::vector<uint16_t> syls;
        for (uint32_t g = r.begin; g < r.end && g < n_groups_; g++) {
            const Key k = key(g);
            syls.assign(k.at, k.at + k.n);
            const WordRange w = group_words(g);
            for (uint32_t i = 0; i < w.count; i++) f(syls, w.begin + i);
        }
    }

private:
    struct Key { const uint16_t * at; uint32_t n; };
    WordIndex() = default;
    bool attach(std::unique_ptr<SectionFile> file, std::string * err);
    // 下面两个按文件里的偏移取数，偏移越界时当作空，文件损坏时不会读到界外
    Key key(uint32_t g) const {
        const uint32_t b = key_off_[g], e = key_off_[g + 1];
        return b < e && e <= n_keys_ ? Key{keys_ + b, e - b} : Key{keys_, 0};
    }
    WordRange group_words(uint32_t g) const {
        const uint32_t b = first_word_[g], e = first_word_[g + 1];
        return b < e && e <= n_words_ ? WordRange{b, e - b} : WordRange{};
    }

    std::unique_ptr<SectionFile> file_;
    std::vector<std::string> syllables_;
    std::unordered_map<std::string, uint16_t> syllable_id_;
    uint32_t n_groups_ = 0, n_words_ = 0, n_keys_ = 0, n_chars_used_ = 0, n_chars_ = 0, n_text_ = 0;
    const uint32_t * two_ = nullptr;        // 前两个音节 → 词组起点：每个首音节一行，第 0 列是它自己的词组，再按次音节排
    const uint32_t * key_off_ = nullptr;    // 词组 → 读音起点；词组按读音的字典序排列，较短的在前
    const uint32_t * first_word_ = nullptr; // 词组 → 第一个词
    const uint16_t * keys_ = nullptr;
    const int32_t * freq_ = nullptr;
    const uint32_t * char_off_ = nullptr;   // 词 → 第一个字
    const uint16_t * chars_ = nullptr;      // 字的编号
    const uint32_t * text_off_ = nullptr;   // 字的编号 → UTF-8
    const char * text_ = nullptr;
};

}  // namespace suzu::input
