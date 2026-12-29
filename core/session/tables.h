// 拼音之外的词表与转换表：自定义短语、英文、中英混合、拆字、符号、单字读音、Emoji、简繁。
// 数据文件先找用户目录再找共享目录，编译成索引后映射使用。按读音编排的表（拆字、中英混合、数字的读法）
// 只存一份全拼数据，编译时按当前方案的打法换算，全拼和各种双拼共用。
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <string_view>
#include <vector>

#include "config/loader.h"
#include "input/session.h"
#include "input/text_table.h"
#include "logic/host.h"

namespace suzu::session {

// OpenCC 的转换：依次过每一组词典，组内从左到右取最长的匹配。读 OpenCC 的 JSON 配置与同名的 .txt 词典
class Converter {
public:
    std::string option;                                       // 控制它的开关
    std::vector<std::shared_ptr<const input::TextTable>> steps;
    std::string convert(const std::string & text) const;
    // 整个词就在表里时给出全部写法（发 → 發、髮），否则逐段转换；没有变化时为空
    std::vector<std::string> forms(const std::string & text) const;
};

// 一串字母像不像英文词：由英文词典统计的三字母模型。给词典里没有的名字找词尾用
class LetterModel {
public:
    explicit LetterModel(const input::TextTable & words);
    static constexpr int kEdge = 26;                          // 词的开头与结尾
    float step(int a, int b, int c) const { return p_[static_cast<size_t>((a * 27 + b) * 27 + c)]; }   // ab 之后接 c 的概率，取对数
private:
    std::vector<float> p_;
};

class Tables {
public:
    struct Sources {
        std::string user_dir, shared_dir, cache_dir;
        std::vector<config::Source> * seen = nullptr;         // 找过的文件（含不存在的）在读取之前的状态，供调用方发现变化
    };
    static std::shared_ptr<const Tables> load(std::shared_ptr<const logic::ConfigReader> cfg, const Sources & src, const input::WordIndex & lex,
                                              const std::vector<std::string> & lex_files, const input::Spelling & spelling);

    std::vector<input::Extra> extras(const std::string & code, const std::string & tag) const;
    std::vector<input::Latin> latin(const std::string & code, uint32_t from, bool lower) const;
    // 打错一键的英文词（见 latin_fix.cpp）：整段就是一个词的，夹在拼音里的
    std::vector<input::Extra> fixed_words(const std::string & code) const;
    std::vector<input::Latin> fixed_latin(const std::string & code, uint32_t from) const;
    std::string readings(std::string_view ch) const;          // 单字的全部读音，常用的在前，以空格分隔
    std::vector<std::string> by_parts(const std::string & schema, const std::string & code, size_t limit) const;   // 部件读音以 code 开头的字，常用的在前
    const Converter * emoji() const { return emoji_.steps.empty() ? nullptr : &emoji_; }
    const Converter * traditional() const { return traditional_.steps.empty() ? nullptr : &traditional_; }

private:
    using Table = std::shared_ptr<const input::TextTable>;
    std::vector<uint32_t> best(const input::TextTable & t, const std::string & code, size_t limit, bool by_length) const;

    bool pinyin(const std::string & s, size_t least = 1) const;   // 整串都能切成打全的音节，每个至少 least 键

    std::vector<char> readable(const std::string & code) const;
    bool inflected(std::string_view code) const;              // 认识的词加了 s、ed、ing 之类的词尾
    bool unlikely(uint32_t word) const;                       // 不当作纠正目标的词：women、Dewey
    bool common(uint32_t word) const;                         // 英文词典的这一条是不是常用词

    struct FixCosts { float slip = 4, rare = 2, unsure = 2; } fix_;   // 改一键的代价；不常用的词、还有别的猜法时另加
    struct LatinScores { float known = -8, unknown = -8, letters = 1.5, lower = -14, lower_letter = 3; } latin_;
    mutable std::once_flag letters_once_;                     // 打到大写才用得上，届时再统计
    mutable std::unique_ptr<const LetterModel> letters_;
    std::unordered_set<std::string> syllables_, heads_;       // 当前方案里音节的打法；它们没打完的样子
    size_t longest_ = 0;                                      // 最长的打法有几键
    std::shared_ptr<const logic::ConfigReader> cfg_;
    Table phrases_, english_, common_, mixed_, parts_, readings_;
    std::string parts_dict_, parts_tag_, parts_prefix_;
    Converter emoji_, traditional_;
};

// 词典 name.dict.yaml 与它 import_tables 引入的全部文件，按先后次序
std::vector<std::string> dictionary_files(const std::string & name, const std::string & user_dir, const std::string & shared_dir,
                                          std::vector<config::Source> * seen = nullptr);

}  // namespace suzu::session
