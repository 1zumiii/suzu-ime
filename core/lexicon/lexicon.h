// 词典索引：候选生成用的词集合，直接读雾凇拼音的词典文件（cn_dicts/base.dict.yaml、ext.dict.yaml）。
// 词典本来就随方案部署到各平台的 Rime 用户目录，因此不另外导出、分发索引文件，换词库也不会与索引脱节。
//
// 只收字数在 [min_chars, max_chars] 之间、每个字都在模型词表里、读音音节数与字数相同的词。
// 同一个词有多种读音时各存一条（多音词），匹配时按词去重、取词频最高的一条。
//
// 输入串的切分：每个位置是一个完整音节，或一个声母（音节的首字母，以及 zh、ch、sh），对应雾凇的简拼规则。
// 音节表取自词典本身出现过的音节，不写死在代码里。
//
// 本层只做查表，不涉及模型与线程；加载后只读，可在多个线程上同时查询。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "model/vocab.h"

namespace suzu {

struct TypoLattice;
struct TypoOptions;
class Keyboard;

struct InputUnit {
    std::string text;     // 音节（如 yang）或声母（如 s、zh）
    bool initial = false; // true：声母，匹配以它开头的任何音节
};
using Segmentation = std::vector<InputUnit>;

struct LatticeWord {
    std::string text;
    TokenSeq tokens;
    int32_t weight = 0;
    bool english = false;   // 英文边：不进模型打分，分数只取 prior
    float prior = 0.f;      // 加在这条边上的先验分（与模型对数概率同一口径）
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
    // 小写英文：只收英文词典里有、至少 lower_min_len 个字母、不能完整切成全拼音节的小写词（bug、test、token），
    // 分数在词典英文的基础上再加 lower_extra。全小写的输入能完整切成全拼（允许末尾音节没打完）时不找英文，
    // 除非开了 lower_ambiguous（高歧义英文识别，wozaixiebug）：这时只收两端落在音节或英文词边界上的词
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

class Lexicon {
public:
    // 读取词典文件；词典里的字须能用 vocab 编码（含词表外字的词不收）。失败时 err 里写原因（只含路径与数字）。
    bool load(const std::vector<std::string> & dict_files, const Vocab & vocab, int min_chars, int max_chars,
              std::string * err);

    size_t size() const { return entries_.size(); }
    size_t lattice_keys() const { return lat_groups_.size(); }
    int min_chars() const { return min_chars_; }
    int max_chars() const { return max_chars_; }

    // 枚举输入串的切分，单元数在 [min_chars, max_chars] 之间，至多 max_segs 种。
    // full_pinyin：输入能否完整切成纯音节（不限单元数）。能切成纯音节的输入视为全拼。
    std::vector<Segmentation> segment(const std::string & input, bool * full_pinyin, int max_segs = 32) const;

    // 匹配所有切分的词，按词去重，按词频降序返回词条下标（即词频名次的顺序）。
    std::vector<uint32_t> match(const std::vector<Segmentation> & segs) const;

    // 构造整句词图（全拼精确 DAG；无法纯全拼到达终点时补充声母单字边兜底）。
    // 返回空表示输入不合法或无法覆盖完整输入。每条边保留词频最高的 max_homophones 个词；含简拼或末尾未完音节的
    // 2～3 字词边改留 max_abbrev 个（<= 0 时同 max_homophones，至多 kLatticeAbbrevMax）：一个声母对上的词远多于一个全拼音节，
    // 只留几个时“医院”（y+y）这类常用词就排不进来
    Lattice build_lattice(const std::string & input, int max_homophones = 7, int max_abbrev = 0) const;

    // 中英混输整句词图：输入含大写字母时，在拼音边之外加英文边（起点是大写字母，或紧跟大写字母、词典里有的小写字母，
    // 终点取词典的每个匹配长度与未知英文的每个位置），英文边之间的中文段用 build_lattice 构图后合并。
    // 不含大写字母、没有英文边或无法覆盖整个输入时返回空
    Lattice build_mixed_lattice(const std::string & input, int max_homophones, int max_abbrev,
                                const MixedOptions & opt) const;

    // 英文词典（雾凇的 en_dicts，每行“词\t编码[\t词频]”）。只收编码全是字母、长度不超过 kEnglishMaxLen 的词
    void load_english(const std::vector<std::string> & files);
    size_t english_size() const { return en_.size(); }

    TokenSeq tokens(uint32_t e) const;
    int weight(uint32_t e) const { return entries_[e].weight; }

    // 词的词典权重（多音词取最大）；不在索引里（单字、四字以上、词表外字）返回 -1。统一排序的词频先验用。
    int word_weight(const TokenSeq & toks) const;

    // 光标换词：这几个字按词典里的读音（每字至多 3 种）组合，找到含原文的同音组时返回组里的其他词
    // （按词频降序，至多 max 个，字数与原文相同）。不是词典里的词、读音对不上或没有同音词时返回空
    std::vector<std::string> homophones(const TokenSeq & toks, size_t max) const;

    // 键盘误触纠错词图（实现与类型见 lexicon_typo.h / .cpp）：先调用 build_lattice 得到精确词图原样保留，
    // 再按模式加纠错音节边，另走一轮 DFS 生成纠错词与 Context 词，追加在各跨度精确词之后
    TypoLattice build_lattice_typo(const std::string & input, int max_homophones, int max_abbrev, const Keyboard & kb,
                                   const TypoOptions & opt) const;

private:
    static constexpr int kLatticeMaxChars = 8;
    static constexpr size_t kLatticeKeepMax = 15;
    static constexpr size_t kLatticeAbbrevMax = 60;

    struct Entry {
        uint16_t tok[3];   // 字的编号（词表不超过 65535 个字）
        uint16_t syl[3];   // 音节编号
        int32_t weight;
        uint8_t n;         // 字数
    };

    bool unit_matches(const InputUnit & u, uint16_t syl) const;
    void segment_from(const std::string & s, size_t pos, Segmentation & cur, std::vector<Segmentation> * out,
                      int max_segs) const;
    bool can_split_full(const std::string & s) const;
    bool full_pinyin(const std::string & s) const;   // s 能否完整切成全拼音节（只用词典里出现过的音节）
    bool pinyin_with_tail(const std::string & s) const;   // 同上，但允许最后一个音节没打完

    struct FreqEntry {
        uint64_t key;     // 字编号序列的哈希
        int32_t weight;
    };
    static uint64_t hash_tokens(const uint16_t * t, size_t n);

    std::vector<Entry> entries_;
    std::vector<FreqEntry> freq_;                              // 按 key 排序，供 word_weight 二分查找
    std::vector<std::string> syllables_;                       // 编号 → 音节
    std::unordered_map<std::string, uint16_t> syllable_id_;
    std::vector<char> initial_ok_;                             // 可作声母的首字母（a～z）
    std::unordered_map<std::string, std::vector<uint32_t>> buckets_;   // 各位置首字母拼成的键 → 词条（按词频降序）

    // 词图索引用紧凑存储：字编号和音节编号放进共用的 uint16 数组，词文本在出词时由字编号拼回（词表里字与编号一一对应）。
    struct LatWord {
        uint32_t tok_off;   // lat_toks_ 里的起点
        int32_t weight;
        uint8_t n;          // 字数
    };
    struct LatGroup {
        uint32_t key_off;   // lat_keys_ 里的起点（音节编号序列）
        uint32_t begin;     // lat_words_ 里的起点，组内按词频降序、已按词去重
        uint8_t key_n;
        uint8_t count;      // 至多 kLatticeKeepMax
    };
    struct LatRange {
        uint32_t begin = 0;
        uint32_t count = 0;
    };
    const LatGroup * find_group(const uint16_t * ids, size_t n) const;
    LatticeWord make_word(const LatWord & w) const;
    void append_words(uint32_t begin, size_t count, std::vector<LatticeWord> * dst) const;

    std::vector<uint16_t> lat_keys_;
    std::vector<uint16_t> lat_toks_;
    std::vector<LatWord> lat_words_;
    std::vector<LatGroup> lat_groups_;                           // 音节编号序列 → 同音词，按键排序供二分查找
    std::unordered_map<std::string, LatRange> lat_initial_;      // 声母（a-z/zh/ch/sh）→ 单字（至多 15 条）
    std::vector<std::string> token_text_;                        // 字编号 → UTF-8 文本
    std::unordered_map<uint16_t, std::vector<uint16_t>> char_syl_;   // 字编号 → 读音（单字词条，按词频降序，至多 3 种）
    size_t max_syllable_len_ = 0;
    int min_chars_ = 2, max_chars_ = 3;

    static constexpr size_t kEnglishMaxLen = 24;
    std::unordered_map<std::string, std::pair<std::string, int32_t>> en_;   // 小写编码 → (词典里的写法, 词频)
};

}  // namespace suzu
