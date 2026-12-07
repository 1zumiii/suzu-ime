// 候选流水线运行器：把上游（suzu_tap 记下的 Rime 候选）、工具 Translator 的输出依次推过工具 Filter 链。
//
// 惰性：fill(n) 只拉到最终候选够 n 个为止；翻页时再 fill 更大的 n，在同一条链上接着推，不从头重跑。
// 输入变了才 begin() 重建链。配置代数变了（热更新）先 reconfigure() 再 begin()。
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "pipeline/stage.h"

namespace suzu::pipeline {

// 上游候选：逐个给出，没有了返回 false
class Source {
public:
    virtual ~Source() = default;
    virtual bool next(Item & out) = 0;
};

class Pipeline {
public:
    Pipeline() = default;
    Pipeline(const Pipeline &) = delete;
    Pipeline & operator=(const Pipeline &) = delete;

    void add_filter(std::unique_ptr<Filter> f) { filters_.push_back(std::move(f)); }
    void add_translator(std::unique_ptr<Translator> t) { translators_.push_back(std::move(t)); }
    void clear_tools();
    bool empty() const { return filters_.empty() && translators_.empty(); }

    // 配置代数变了才调用各工具的 configure()
    void reconfigure(ToolHost & host, uint32_t gen);
    uint32_t config_gen() const { return gen_; }

    // 新输入：重置链，跑匹配的 Translator。src 在下一次 begin() 之前必须一直有效
    void begin(const InputView & in, Source & src);
    // 让最终候选至少有 n 个（或上游与链都已用完）。返回当前最终候选数
    size_t fill(size_t n);
    bool exhausted() const { return done_; }
    const std::vector<Item> & items() const { return out_; }
    std::vector<Item> & items() { return out_; }
    // 统计：本次输入从上游拉了多少个候选（测试与诊断用）
    size_t pulled() const { return pulled_; }

private:
    struct Link : Sink {
        Pipeline * p = nullptr;
        size_t next = 0;   // 下游在 active_ 里的位置；等于 active_.size() 时写入 out_
        void push(Item && it) override;
    };
    void push_from(size_t stage, Item && it);
    void push_upstream(Item && it);
    void emit_translated(int upto);   // 推出 order() <= upto 的翻译器候选

    std::vector<std::unique_ptr<Filter>> filters_;
    std::vector<std::unique_ptr<Translator>> translators_;
    uint32_t gen_ = 0;
    bool configured_ = false;

    std::vector<Filter *> active_;
    std::vector<Link> links_;     // links_[i]：active_[i] 的下游
    struct Pending { int order; Item item; };
    std::vector<Pending> pending_;    // 翻译器输出，按 order 稳定排序
    size_t pending_pos_ = 0;
    std::vector<Item> scratch_;
    Source * src_ = nullptr;
    std::vector<Item> out_;
    size_t pulled_ = 0;
    int rime_seen_ = 0;
    bool done_ = true;
};

}  // namespace suzu::pipeline
