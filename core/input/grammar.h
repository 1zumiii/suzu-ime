// 只读 .gram 语法模型（万象等，Rime::Grammar/1.0 格式），用来给相邻的词打搭配分。
// 文件用内存映射读取，格式不符或损坏时打开失败，不影响无模型输入。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "input/lattice.h"

namespace suzu::input {

struct GrammarOptions {
    int max_chars = 5;            // 一次搭配最多看几个字（上文与当前词合计）
    int min_chars = 2;            // 不足这个字数的搭配按弱搭配计
    double collocation = -12, none = -12, weak = -24, rear = -18;
};

class MappedFile;

class Grammar {
public:
    static std::shared_ptr<const Grammar> open(const std::string & path, std::string * err, GrammarOptions opt = {});
    ~Grammar();
    // context 之后接 word 的分数；rear 表示 word 是句尾
    double score(std::string_view context, std::string_view word, bool rear) const;

private:
    Grammar() = default;
    bool step(uint32_t & node, unsigned char c) const;
    int value(uint32_t node) const;   // 没有对应词条时返回 -1

    std::unique_ptr<MappedFile> map_;
    const uint32_t * units_ = nullptr;
    size_t count_ = 0;
    GrammarOptions opt_;
};

// 把语法模型接到整句搜索上：看前两个词，搭配分取代固定的分词代价。算过的搭配跨按键复用：
// 按散列值存进固定大小的表，位置冲突时后来的覆盖先前的，常驻内存不随输入增长
class GrammarScorer final : public PathScorer {
public:
    GrammarScorer(std::shared_ptr<const Grammar> g, ScoreOptions opt) : grammar_(std::move(g)), base_(opt.word_penalty) {}
    int history() const override { return 2; }
    bool score(std::string_view context, const std::vector<Request> & reqs, float * out) override;

private:
    std::shared_ptr<const Grammar> grammar_;
    float base_;
    struct Slot { uint64_t key = 0; float value = 0; };
    std::vector<Slot> cache_;
};

}  // namespace suzu::input
