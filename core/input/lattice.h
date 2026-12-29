// 词图与整句搜索。词图把拼写图上能连成词的路径找出来；搜索在词图上取前若干条整句。
// 评分器（语法模型、神经模型）只给路径加分，不产生候选。它失败或超时时，本次查询按基础分继续，不会没有结果。
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "input/spelling.h"
#include "input/user_words.h"
#include "input/word_index.h"

namespace suzu::input {

struct ScoreOptions {
    float word_penalty = -13.8f;     // 整句里每多一个词
    float log_total = 18.42f;        // 词频取对数后减去它，与用户词同一口径
    float min_freq = 0.5f;           // 没有词频的词按这个算
};

// 同一起止、同一读音的一组词。系统词按词频降序，不截断
struct WordGroup {
    uint32_t begin = 0, end = 0;
    std::vector<uint16_t> syllables;
    float cost = 0.f;                       // 拼写代价合计
    float slip = 0.f;                       // 其中模糊音与误触的
    Match match = Match::Exact;             // 各音节里最差的匹配
    uint32_t pairs = 0;                     // 用到的模糊音
    bool repaired = false;                  // 含猜出来的手误
    WordIndex::WordRange words;
    std::vector<UserWords::Hit> user;       // 英文段的文字也放在这里，此时 syllables 为空
    bool fixed = false;                     // 打错一键的英文，user 里是纠正后的词
    std::string code = {};                  // 夹着字母的短语：整个词的读音，字母段前面带“/”。其余为空
};

// 编码打完后还能接着打下去的词（zhonghuarenmin → 中华人民共和国）
struct Continuation {
    WordGroup group;                        // syllables 是整个词的读音，words 与 user 为空
    std::string text;
    float score = 0.f;
};

struct Lattice {
    SyllableGraph graph;
    std::vector<std::vector<WordGroup>> out;   // 下标为起点
    std::vector<Continuation> more;            // 从起点打到末尾、词还没完的，按词频降序
    bool lettered = false;                     // 放进了夹着字母的短语
};

struct LatticeOptions {
    int continuations = 3;                  // 最多给几个没打完的词
    int min_typed = 3;                      // 至少打了几个音节才给
};

class Dictionary {   // 系统词与用户词合在一起的只读视图
public:
    // phrases 是从连着上屏的几段拼出来的短语，与用户词一样参与查找，用户词里删掉的不出
    Dictionary(const WordIndex & lex, const UserWords & user, ScoreOptions opt, const UserWords * phrases = nullptr)
        : lex_(lex), user_(user), phrases_(phrases), opt_(opt) {}
    // 原码里哪些字母是短语里的字母段。它们拼不成音节，或会被当成手误，切分时要先告诉拼写层
    std::vector<Latin> letters(const std::string & raw, uint32_t from, const Spelling & spelling) const;
    // raw 是切分用的原码，用来对短语里的字母
    Lattice build(SyllableGraph graph, const std::string & raw = {}, const LatticeOptions & opt = {}) const;
    float prior(uint32_t word) const;
    std::string code(const std::vector<uint16_t> & syllables) const;
    std::string code(const WordGroup & g, std::string_view text) const;   // 英文段为“/”加小写的文字，与读音分开
    Typed typed(const WordGroup & g) const;
    const WordIndex & lexicon() const { return lex_; }
    const ScoreOptions & options() const { return opt_; }

private:
    struct Walk;
    void walk(Walk & w, uint32_t at, WordIndex::Range r, bool in_user, float cost, float slip, Match match, uint32_t pairs) const;
    void letters(Walk & w, uint32_t at, float cost, float slip, Match match, uint32_t pairs) const;
    void extend(Walk & w, WordIndex::Range r, bool in_user, float cost, float slip, Match match) const;
    const WordIndex & lex_;
    const UserWords & user_;
    const UserWords * phrases_;
    ScoreOptions opt_;
};

// 路径上的一个词；沿 prev 往回走得到完整历史
struct PathNode {
    const PathNode * prev = nullptr;
    const WordGroup * group = nullptr;
    std::string_view text;
    double base = 0, extra = 0;     // 累计：基础分、评分器加的分
};

class PathScorer {
public:
    struct Request { const PathNode * prev; const WordGroup * group; std::string_view text; bool last; };
    virtual ~PathScorer() = default;
    // 分数取决于前面几个词；负数表示取决于全部历史。历史不同的路径不会被合并
    virtual int history() const = 0;
    // 给每个请求写一个加分；返回 false 表示本次查询不再使用评分器
    virtual bool score(std::string_view context, const std::vector<Request> & reqs, float * out) = 0;
};

struct SearchOptions {
    int beam = 12;                 // 每个位置保留几条
    int homophones = 7;            // 整句里每组同音词取前几个
    int span_words = 40;           // 同一起止的各组合起来取前几个（简拼时一段编码对应上千组）
    int sentences = 2;             // 最多返回几条
};

struct Sentence {
    struct Part { std::string text; const WordGroup * group; };
    std::vector<Part> parts;
    std::string text;
    double score = 0, base = 0;    // 总分、不含评分器的分数
};

struct SearchResult {
    std::vector<Sentence> sentences;   // 至少两个词；按分数降序，文字不重复
    // 一个词就覆盖全部编码的路径里最高的基础分，与整句的 base 比较。评分器的分数随词数累加，不能用来比词与整句
    double best_word = -1e300;
    bool degraded = false;             // 评分器中途失败或超时
};

// expired 返回 true 时停用评分器（基础搜索仍会做完）
SearchResult search(const Dictionary & dict, const Lattice & lat, std::string_view context, PathScorer * scorer,
                    const SearchOptions & opt, const std::function<bool()> & expired = {});

}  // namespace suzu::input
