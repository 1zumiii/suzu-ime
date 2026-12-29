// 拼写层：把原码变成“一段原码可能是哪些音节”的图。搜索层只认这张图，不知道全拼、双拼还是九键。
// 位置一律是原码的 UTF-8 字节下标，区间左闭右开。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "input/spelling_habits.h"

namespace suzu::logic::shuangpin { struct SchemeDef; }

namespace suzu::input {

// 由好到坏。Typo：规则表里的误触；Repair：规则表之外、猜出来的一处手误；Completion：末尾没打完的音节；Abbrev：只打了声母
enum class Match : uint8_t { Exact, Fuzzy, Typo, Repair, Completion, Abbrev };

struct SyllableEdge {
    uint32_t end = 0;                 // 后面紧跟的隔音符算在这条边里
    std::vector<uint16_t> syllables;  // 这段原码可能的音节（词库的音节编号）
    Match match = Match::Exact;
    float cost = 0.f;                 // 拼写代价，不大于 0
    uint32_t pairs = 0;               // 用到的模糊音，位为 logic::spelling::Pair
    // 两个音节交界处的两键打反时（nihao 打成 nhiao），一条边含两个音节：next 是后一个，mid 是两者的分界
    std::vector<uint16_t> next = {};
    uint32_t mid = 0;
};

// 编码里的一段可能是英文（nihaohello 的 hello）
struct Latin {
    uint32_t begin = 0, end = 0;
    std::string text;                 // 为空：学过的短语里的字母段，与简拼等别的读法一起留着，不分主次
    float score = 0.f;                // 与拼音词同一口径
    bool sure = false;                // 带大写，几乎一定是英文
    float slip = 0.f;                 // 打错了一键、text 是纠正后的词时为它的代价（已含在 score 里），小于 0
};

struct SyllableGraph {
    uint32_t start = 0;               // 第一个音节的起点（跳过开头的隔音符）
    uint32_t reach = 0;               // 能连续切到的最远位置；其后的原码无法识别
    std::vector<std::vector<SyllableEdge>> out;   // 下标为起点；只保留能走到 reach 的边
    std::vector<Latin> latin;         // 接得上的英文段；在 out 里是没有音节的边，查词时自动跳过
};

class Spelling {
public:
    virtual ~Spelling() = default;
    // from 之前的原码已经选定，不再参与切分
    // 模糊音的代价由 pairs 给出，随个人习惯变化
    // latin 是可能为英文的各段，前后接得上拼音的才留下
    virtual SyllableGraph parse(const std::string & raw, uint32_t from, const PairCosts & pairs, std::vector<Latin> latin = {}) const = 0;
    // 从每个位置起能拼成的完整音节，不管前后接不接得上；没有简拼与猜出来的手误，代价不填
    virtual std::vector<std::vector<SyllableEdge>> whole(const std::string & raw) const { (void)raw; return {}; }
    // 方案用到的按键；其余字符不进入拼写
    virtual bool is_key(char c) const = 0;
    virtual uint32_t pairs() const { return 0; }   // 开着哪几种模糊音
    // 每个音节（下标为编号）一字不差的打法；给按读音编排的文字表换算按键用
    virtual std::vector<std::vector<std::string>> spellings() const { return {}; }
};

struct SpellingCosts {   // 与词频的对数同一口径
    // fuzzy 只用于认不出是哪一对的模糊音，其余见 SpellingHabits
    float fuzzy = -4.f, typo = -7.f, abbrev = -1.f, completion = -0.7f;
    float guess = -10.f;   // 整段本来就能拼完，却把末尾当作没打完（bia 不看作“币啊”，看作“边”）：另加的代价
    float early = -18.f;   // 同上，但末尾本身就是一个音节（daxu 也可能是还没打完的“大学”）
    float latin = -10.f;   // 整段本来就能拼完，却把其中一段全小写的看作英文：另加的代价
    float beside = -12.f;  // 不用简拼、把一段看作英文就能拼完时，每处简拼另加的代价
    // 规则表之外的手误，整段只猜一处：相邻两键打反、多打一键、少打一键、按到邻键
    float swapped = -14.f, extra = -14.f, missing = -14.f, nearby = -14.f;
    float split = -4.f;  // 一个完整音节被拆成两个（xian → xi an）：保留，但不与不拆的平起平坐
};

// 按拼写规则切分。规则写法见 logic/spelling_rules.h，全拼、双拼、九键都用它。
// 整段都能拼成完整音节时不考虑简拼；拼不完（末尾没打完，或中间只有声母）时两者一起考虑。
class RuleSpelling : public Spelling {
public:
    struct Options {
        bool typo_rules = false;                  // 派生规则里有误触容错（全拼方案）
        bool slips = true;                        // 有误触容错时，拼不通的编码再猜一处手误
        std::string keys = "abcdefghijklmnopqrstuvwxyz";
        // 一个键对几个声母（九键）：短编码总是带上简拼（96 → 我们），长编码只差末尾没打完时不放开整串的简拼——
        // 那样每个位置都有上百个音节，既慢又没有用
        size_t keypad = 0;                        // 几个键以内算短，0 为普通键盘
        SpellingCosts costs;
    };
    RuleSpelling(const std::vector<std::string> & syllables, const std::vector<std::string> & rules, Options opt);
    SyllableGraph parse(const std::string & raw, uint32_t from, const PairCosts & pairs, std::vector<Latin> latin = {}) const override;
    std::vector<std::vector<SyllableEdge>> whole(const std::string & raw) const override;
    uint32_t pairs() const override { return pairs_; }
    bool is_key(char c) const override { return keys_.find(c) != std::string::npos; }
    std::vector<std::vector<std::string>> spellings() const override;
    const std::vector<std::string> & skipped_rules() const { return skipped_; }

private:
    struct Reading { Match match; float cost; uint32_t pairs; std::vector<uint16_t> syllables; };   // 同一拼写里打法相同的一组音节
    using Readings = std::vector<Reading>;
    bool repair(const std::string & raw, SyllableGraph & g) const;
    static void add(Readings & v, Match m, float cost, uint32_t pairs, uint16_t syllable);

    std::unordered_map<std::string, Readings> full_, abbrev_, prefix_;
    std::string keys_;
    SpellingCosts costs_;
    size_t max_len_ = 0;
    bool slips_ = false;
    size_t keypad_ = 0;
    uint32_t pairs_ = 0;
    std::vector<std::string> skipped_;
};

// 双拼。extra 作用于全拼音节，排在方案规则之前（设置里选的模糊音）
std::shared_ptr<const RuleSpelling> shuangpin(const std::vector<std::string> & syllables, const logic::shuangpin::SchemeDef & scheme,
                                              const std::vector<std::string> & extra = {});

// 最基本的全拼：支持 ü 的两种写法（nue/nve、ju/jv）和手动隔音符，没有简拼、模糊音和误触容错
class FullPinyin final : public RuleSpelling {
public:
    explicit FullPinyin(const std::vector<std::string> & syllables);
};

}  // namespace suzu::input
