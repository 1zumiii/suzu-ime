// 业务层用的候选与上屏记录：只有数据，不依赖 librime。适配层负责与 rime::Candidate 互转。
#pragma once
#include <cstddef>
#include <optional>
#include <string>

namespace suzu::logic {

// 不依赖 Rime 的输入核心给出的基础分：词频与读音代价都已算在内，排序时不再另扣模糊音
struct BaseScore {
    double total = 0;
    double slip = 0;        // 其中模糊音与误触的代价，不大于 0。词频与模型重复，这一项模型不知道，用模型时另行计入
    double own = 0;         // 其中个人词频比词库高出的部分，不小于 0。模型同样不知道
};

struct Cand {
    std::string text;
    std::string type;       // phrase、user_phrase、sentence、completion……
    std::string comment;
    std::string preedit;
    size_t start = 0, end = 0;
    double quality = 0;
    int src = -1;           // 适配层用：原候选的编号；业务层新造的候选为 -1
    bool shadow = false;    // 原候选换了注释（ShadowCandidate）：src 有效，comment 为新注释
    std::optional<BaseScore> base = std::nullopt;
    bool pinned = false;    // 置顶候选（pin_cand_filter 按用户配置提到最前的词及其派生候选）：AI 重排不动它们
    bool after_first = false;   // 不占首位（星期、农历等与简拼同码的小工具）：不参与打分，排完后跟在首选后
    bool latin = false;     // 词典里的英文词，正好打完（bug）：与能打出这段编码的拼音词一起排序（见 latin_word.h）
    bool exact = false;     // 按拼音一字不差打出来的
    bool verbatim = false;  // 学来的、夹着字母的短语（傻子小o）：照用户打过的样子给出，不加空格；模型打不了分，排完放回原处
    std::string fixed = {};     // 整句里有打错一键的英文时，改对以后的编码
    int not_before = 0;     // 降频候选（cold_word_drop）：排完后前面至少留这么多个别的候选，0 为没有降频
};

struct CommitRecord {
    std::string text;
    std::string type;
};

// 不参与打分、排完后放回原处的候选：用户写明位置的映射，以及文字表里汉字与字母混写的词（打call，模型打不了分）。
// 后者只有不依赖 Rime 的核心会标出基础分
inline bool has_letter(const std::string & s) {
    for (char ch : s) if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) return true;
    return false;
}
inline bool mixes_letters(const std::string & s) {
    bool letter = false, other = false;
    for (char ch : s) {
        letter = letter || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        other = other || static_cast<unsigned char>(ch) >= 0x80;
    }
    return letter && other;
}
// 两个字母时多半是简拼：没打完的英文词（oc→OCSP）和中英混写（aq→阿Q）让出首位，正好打完的英文词照旧
inline bool yields_first(size_t code_len, bool finished, const std::string & text) {
    return code_len == 2 && (finished ? mixes_letters(text) : has_letter(text));
}
inline bool keeps_place(const Cand & c) {
    if (c.type == "emoji_custom" || c.verbatim) return true;
    return c.base && (c.type == "table" || c.type == "user_table" || c.type == "completion") && mixes_letters(c.text);
}
// 不依赖 Rime 的核心在词图里认出英文的整句（你好Hello）
inline bool latin_sentence(const Cand & c) { return c.base && c.type == "sentence" && mixes_letters(c.text); }
// 两句里的英文相同，不计大小写
inline bool same_latin(const std::string & a, const std::string & b) {
    const auto letters = [](const std::string & s) {
        std::string v;
        for (char ch : s) if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) v += static_cast<char>(ch | 0x20);
        return v;
    };
    return letters(a) == letters(b);
}

}  // namespace suzu::logic
