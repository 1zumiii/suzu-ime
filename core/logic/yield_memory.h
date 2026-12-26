// 让位：同一串拼音下，引擎排出的首选总被改掉时，让用户常改选的词排到它前面。
// 记两样：每个词在这串拼音下要过几次；某个首选连续几次被改成别的词（要了一次首选就清零）。
// 是否让位由固定系数的逻辑回归决定，模型分差也在其中，两边都没有否决权。
// 记在用户目录的 recent_yields.tsv，不参与同步：
//   时间戳<Tab>拼音<Tab>引擎的首选<Tab>所选词            每次选词一行
//   时间戳<Tab>拼音<Tab>词<Tab>次数<Tab>=                整理后的次数
//   时间戳<Tab>拼音<Tab>首选<Tab>词<Tab>次数<Tab>!       整理后的连续改选
// 不加锁，由持有它的 PersonalPairs 保护。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace suzu::logic {

struct YieldRival {
    std::string word;      // 首选以外，这串拼音下要得最多的词
    double top_count = 0, count = 0;
    int rejects = 0;       // 首选连续被改成 word 的次数
};
// model_diff：λ·(rival 的模型分 − 首选的模型分)，没有时为空
bool should_yield(const YieldRival & r, std::optional<double> model_diff);

class YieldMemory {
public:
    void init(const std::string & path);
    void clear();
    struct Count {
        std::string word;
        double n = 0;
        int64_t t = 0;
        bool operator==(const Count & o) const { return word == o.word && n == o.n && t == o.t; }
    };
    struct Reject {
        std::string top, word;
        int n = 0;
        int64_t t = 0;
        bool operator==(const Reject & o) const { return top == o.top && word == o.word && n == o.n && t == o.t; }
    };
    struct Row { std::vector<Count> counts; std::vector<Reject> rejects; };
    struct Undo { std::string input, top, word, line; Row before, after; };
    // 记一次选词，返回撤回要用的原状；没有记时为空
    std::optional<Undo> record(const std::string & input, const std::string & top, const std::string & word, int64_t ts);
    void revert(const Undo & u);
    std::optional<YieldRival> rival(const std::string & input, const std::string & top) const;

private:
    void apply(const std::string & input, const std::string & top, const std::string & word, int64_t ts);
    void compact(int64_t now);
    std::string path_;
    std::unordered_map<std::string, Row> rows_;
};

}  // namespace suzu::logic
