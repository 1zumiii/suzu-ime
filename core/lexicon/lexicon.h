// 词典索引：候选生成与整句词图用的词集合，直接读雾凇/白霜词典文件。
// 词典本来就随方案部署到各平台的 Rime 用户目录，因此不另外导出、分发索引文件，换词库也不会与索引脱节。
//
// 词表解耦（ime-172 D2）：
//   - 索引只存文本：字用词典自己的字表编号（CharSeq），load 不需要 Vocab，换模型时无需重读词典。
//   - 模型视图 ModelBinding：bind(vocab) 生成，绑定“这一代索引 + 这份词表”。它决定哪些字、词条、音节和声母组
//     在这个模型下可编码。查询经 LexiconSnapshot 使用视图时，切分、可达性、同音名额都先过滤后截断，与原加载期过滤一致。
//   - 文本查询与模型编码分开：编码只能经 ModelBinding::encode，拒绝别的索引代次、词表外字和无效编号。
//   - LexiconSnapshot：同一次查询持有的不可变“索引 + 视图”快照，构造时核对二者属于同一代；cache_key 同时包含索引代次和视图编号。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "lexicon/stand_in.h"
#include "model/vocab.h"

namespace suzu {

struct TypoLattice;
struct TypoOptions;
class Keyboard;

using CharSeq = std::vector<uint16_t>;   // 词典字表编号；与模型编号是不同的类型，不能互相赋值

struct InputUnit {
    std::string text;     // 音节（如 yang）或声母（如 s、zh）
    bool initial = false; // true：声母，匹配以它开头的任何音节
};
using Segmentation = std::vector<InputUnit>;

struct LatticeWord {
    std::string text;
    CharSeq chars;            // 词典字表编号（同一代索引内的稳定词标识）
    uint64_t lexicon_id = 0;  // 产出它的索引代次；编码时核对
    TokenSeq tokens;          // 只由 LexiconSnapshot 经 ModelBinding::encode 填写；文本查询不填
    int32_t weight = 0;
    bool english = false;     // 英文边：tokens 有替身时按替身打分，没有时不进模型，分数只取 prior
    float prior = 0.f;        // 加在这条边上的先验分（与模型对数概率同一口径）
};

// 中英混输词图的先验分（与模型对数概率同一口径，均为负数或 0）。英文边不进模型，分数 = edge + 每字母分 × 字母数；
// 中文边上每个大写字母扣 cap_pinyin（大写是英文意图的强信号，但不排除大写的拼音）
struct MixedOptions {
    float dict_letter = -0.6f;    // 英文词典里有的词，每个字母
    float unk_letter = -2.0f;     // 词典里没有的英文，每个字母（-1.2 时英文会吞掉后面的拼音）
    float edge = -2.0f;           // 每条英文边（语言切换）
    float cap_pinyin = -2.0f;     // 中文边上每个大写字母
    float case_variant = -0.5f;   // 用词典的标准大小写代替用户输入的大小写
    int ctx_mode = 2;             // 英文边之后模型看到的上文：0 截断，1 跳过英文，2 用逗号占位，3 用 [UNK] 占位
    bool lower = false;
    bool lower_ambiguous = false;
    float lower_extra = -1.0f;
    int lower_min_len = 3;
};

struct LatticeSpan {
    size_t end = 0;                   // 清理掉分隔符后的字节偏移
    std::vector<LatticeWord> words;   // 按词频降序，已按文本去重
};

using Lattice = std::vector<std::vector<LatticeSpan>>;

class Lexicon;
class LexiconSnapshot;

// 联想候选池里的一个词（见 LexiconSnapshot::predict_pool）
struct PredictWord {
    std::string text;
    TokenSeq tokens;     // 模型编号
    int32_t weight = 0;  // 词典权重
};

// 一个模型词表在一代索引上的视图。只能由 Lexicon::bind 生成，内容不公开。
class ModelBinding {
public:
    uint64_t lexicon_id() const { return lexicon_id_; }
    uint64_t id() const { return id_; }               // 每次 bind 唯一；缓存键用
    const Vocab & vocab() const { return *vocab_; }
    bool usable() const { return has_entries_; }      // 无可编码词条时为 false（等价于原加载失败）

    // 编码一个词：必须来自同一代索引，每个字都映射到词表内的有效编号。失败返回 false，out 清空
    bool encode(const LatticeWord & w, TokenSeq * out) const;
    bool encode(const Lexicon & lex, uint32_t entry, TokenSeq * out) const;
    bool encode_text(const std::string & text, TokenSeq * out) const;   // 任意文字；有词表外的字时失败

private:
    friend class Lexicon;
    friend class LexiconSnapshot;
    ModelBinding() = default;
    bool encode_chars(const uint16_t * c, size_t n, TokenSeq * out) const;

    uint64_t lexicon_id_ = 0, id_ = 0;
    std::shared_ptr<const Vocab> vocab_;
    std::vector<Token> to_model_;      // 字表编号 → 模型编号，-1 为词表外
    std::vector<char> syl_ok_;         // 音节编号 → 是否有可编码的词条用到它
    std::vector<uint16_t> syl_order_;  // 启用的音节按原实现的登记顺序
    std::vector<char> initial_ok_;     // a～z：可编码音节的首字母
    size_t max_syl_len_ = 0;
    std::vector<char> group_ok_;       // 词图组下标 → 组内有可编码的词
    std::unordered_set<std::string> initial_keys_;   // 有可编码单字的声母组
    bool has_entries_ = false;
};

class Lexicon {
public:
    // 读取词典文件为纯文本索引（不依赖模型词表）。失败时 err 里写原因（只含路径与数字）。
    bool load(const std::vector<std::string> & dict_files, int min_chars, int max_chars, std::string * err);

    // 英文词典（雾凇的 en_dicts，每行“词\t编码[\t词频]”）。只收编码全是字母、长度不超过 kEnglishMaxLen 的词
    void load_english(const std::vector<std::string> & files);
    // 英文词的中文替身（en_gloss.txt），见 stand_in.h
    bool load_stand_ins(const std::string & path) { return stand_ins_.load(path); }

    uint64_t id() const { return id_; }   // 每次成功加载唯一
    // 为一个模型词表建视图（O(字表 + 词条)）。词表须在视图存活期间有效，按 shared_ptr 持有
    std::shared_ptr<const ModelBinding> bind(std::shared_ptr<const Vocab> vocab) const;
    // 视图属于这一代索引；b 为空（无模型）也算兼容
    bool compatible(const ModelBinding * b) const { return !b || b->lexicon_id_ == id_; }

    size_t size() const { return entries_.size(); }
    size_t lattice_keys() const { return lat_groups_.size(); }
    size_t english_size() const { return en_.size(); }
    int min_chars() const { return min_chars_; }
    int max_chars() const { return max_chars_; }
    std::string text(uint32_t e) const;
    int weight(uint32_t e) const { return entries_[e].weight; }

private:
    friend class ModelBinding;
    friend class LexiconSnapshot;

    // 带视图参数的内部查询接口：仅供 LexiconSnapshot 调用，外部消费者只经快照查询和编码
    std::vector<Segmentation> segment(const std::string & input, const ModelBinding * b, bool * full_pinyin,
                                      int max_segs = 32) const;
    std::vector<uint32_t> match(const std::vector<Segmentation> & segs, const ModelBinding * b) const;
    Lattice build_lattice(const std::string & input, int max_homophones, int max_abbrev, const ModelBinding * b) const;
    Lattice build_mixed_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                const MixedOptions & opt, const ModelBinding * b) const;
    TypoLattice build_lattice_typo(const std::string & input, int max_homophones, int max_abbrev,
                                   const Keyboard & kb, const TypoOptions & opt, const ModelBinding * b) const;
    int word_weight(const std::string & text, const ModelBinding * b) const;
    std::vector<std::string> homophones(const std::string & text, size_t max, const ModelBinding * b) const;
    std::vector<PredictWord> predict_pool(size_t max_multi, int max_chars, const ModelBinding * b) const;

    static constexpr int kLatticeMaxChars = 8;
    static constexpr size_t kLatticeKeepMax = 15;
    static constexpr size_t kLatticeAbbrevMax = 60;

    struct Entry {
        uint16_t tok[3];   // 字表编号
        uint16_t syl[3];   // 音节编号
        int32_t weight;
        uint8_t n;         // 字数
    };
    struct LatWord {
        uint32_t tok_off;
        int32_t weight;
        uint8_t n;
    };
    struct LatGroup {
        uint32_t key_off;
        uint32_t begin;
        uint8_t key_n;
        uint32_t count;     // 加载时不截，查询时按视图先过滤再截到 kLatticeKeepMax
    };
    struct LatRange {
        uint32_t begin = 0;
        uint32_t count = 0;
    };
    struct FreqEntry {
        uint64_t key;
        int32_t weight;
    };
    struct OrphanSyl {
        CharSeq chars;
        std::vector<uint16_t> syls;
        uint32_t pos;
    };

    int syl_lookup(const std::string & s, const ModelBinding * b) const;
    bool syl_on(uint16_t id, const ModelBinding * b) const { return !b || b->syl_ok_[id]; }
    size_t max_syl(const ModelBinding * b) const { return b ? b->max_syl_len_ : max_syllable_len_; }
    bool init_on(char c, const ModelBinding * b) const;
    bool has_initial(const std::string & key, const ModelBinding * b) const;
    bool entry_ok(const Entry & e, const ModelBinding * b) const;
    bool accept(const LatWord & w, const ModelBinding * b) const;
    const LatGroup * find_group(const uint16_t * ids, size_t n, const ModelBinding * b) const;
    LatticeWord make_word(const LatWord & w) const;
    void append_words(uint32_t begin, size_t count, size_t keep, const ModelBinding * b,
                      std::vector<LatticeWord> * dst) const;
    std::vector<uint32_t> retained(const LatGroup & g, const ModelBinding * b) const;
    CharSeq lookup_chars(const std::string & text) const;

    bool unit_matches(const InputUnit & u, uint16_t syl) const;
    void segment_from(const std::string & s, size_t pos, Segmentation & cur, std::vector<Segmentation> * out,
                      int max_segs, const ModelBinding * b) const;
    bool can_split_full(const std::string & s, const ModelBinding * b) const;
    bool full_pinyin(const std::string & s, const ModelBinding * b) const;
    bool pinyin_with_tail(const std::string & s, const ModelBinding * b) const;
    static uint64_t hash_tokens(const uint16_t * t, size_t n);

    uint64_t id_ = 0;
    std::vector<Entry> entries_;
    std::vector<FreqEntry> freq_;
    std::vector<std::string> syllables_;
    std::unordered_map<std::string, uint16_t> syllable_id_;
    std::vector<char> initial_ok_;
    std::unordered_map<std::string, std::vector<uint32_t>> buckets_;
    std::vector<OrphanSyl> orphan_syls_;

    std::vector<uint16_t> lat_keys_;
    std::vector<uint16_t> lat_toks_;
    std::vector<LatWord> lat_words_;
    std::vector<LatGroup> lat_groups_;
    std::unordered_map<std::string, LatRange> lat_initial_;
    std::vector<std::string> token_text_;
    std::unordered_map<std::string, uint16_t> char_id_;
    std::unordered_map<uint16_t, std::vector<uint16_t>> char_syl_;
    size_t max_syllable_len_ = 0;
    int min_chars_ = 2, max_chars_ = 3;

    static constexpr size_t kEnglishMaxLen = 24;
    std::unordered_map<std::string, std::pair<std::string, int32_t>> en_;
    StandIns stand_ins_;
};

// 同一次查询持有的不可变“索引 + 视图”快照。make 核对二者属于同一代，不匹配或视图不可用时返回空指针。
class LexiconSnapshot {
public:
    static std::shared_ptr<const LexiconSnapshot> make(std::shared_ptr<const Lexicon> lex,
                                                       std::shared_ptr<const ModelBinding> model);
    const Lexicon & lexicon() const { return *lex_; }
    const ModelBinding * model() const { return model_.get(); }
    size_t size() const { return lex_->size(); }
    size_t english_size() const { return lex_->english_size(); }
    uint64_t lexicon_id() const { return lex_->id(); }
    uint64_t binding_id() const { return model_ ? model_->id() : 0; }
    std::string cache_key() const;   // 索引代次 + 视图编号；同一代索引换模型后键也不同

    std::vector<Segmentation> segment(const std::string & input, bool * full_pinyin, int max_segs = 32) const;
    std::vector<uint32_t> match(const std::vector<Segmentation> & segs) const;
    bool encode(uint32_t entry, TokenSeq * out) const;

    Lattice lattice(const std::string & input, int max_homophones = 7, int max_abbrev = 0,
                    size_t * rejected = nullptr) const;
    Lattice mixed_lattice(const std::string & input, int max_homophones, int max_abbrev, const MixedOptions & opt,
                          size_t * rejected = nullptr) const;
    TypoLattice typo_lattice(const std::string & input, int max_homophones, int max_abbrev, const Keyboard & kb,
                             const TypoOptions & opt, size_t * rejected = nullptr) const;

    // 这句里的英文都按替身打过分
    // 英文词的中文意思与常用程度
    const StandIns & stand_ins() const { return lex_->stand_ins_; }
    bool latin_scored(const std::string & text) const { return model_ && lex_->stand_ins_.covers_latin(text, *model_); }

    int word_weight(const std::string & text) const;
    std::vector<std::string> homophones(const std::string & text, size_t max) const;

    // 联想的候选池：词库里全部单字，加按词频取前 max_multi 个 2～max_chars 字词。同字形只留一条（取最大词频），
    // 只收每个字都能编码的词，按词频降序
    std::vector<PredictWord> predict_pool(size_t max_multi, int max_chars) const;

private:
    std::shared_ptr<const Lexicon> lex_;
    std::shared_ptr<const ModelBinding> model_;
};

}  // namespace suzu
