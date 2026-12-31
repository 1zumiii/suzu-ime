// 精排阶段：组合打完分后，第一名领先不多时，用带记忆的精排模型重排前几名。只在引擎的工作线程上使用。
// 精排失败时原样保留组合的分数。
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "model/memo_track.h"

namespace suzu {

struct RefineOptions {
    double weight = 0.4;   // 精排模型的权重，组合占其余部分
    int top = 8;           // 只比较前几名
    double margin = 2.5;   // 第一名领先第二名超过这么多（对数概率）就不再比较
};

// 光标前真正看得见的文字（不含续接）。serial 在文字变化或停顿过久时加一：记忆只由看过的文字决定，
// 所以 serial 相同的请求结果相同，可以共用缓存
struct SeenText {
    std::string text;      // 空 = 不用记忆（没有给，或在受限输入框里）
    int64_t at = 0;        // 秒
    uint64_t serial = 0;
};

// 要重排的候选下标，按分数从高到低；不需要时为空。usable[i] 为 0 的候选不参与
std::vector<size_t> refine_pick(const std::vector<double> & scores, const std::vector<char> & usable,
                                const RefineOptions & opt);
// 合并分数，再整体平移到最高分不变：没有参与的候选仍排在后面，与生成的候选比较时口径也不变
void refine_merge(const std::vector<size_t> & picked, const std::vector<double> & refined, double weight,
                  std::vector<double> * scores);

class RefineStage {
public:
    using Loader = std::function<std::unique_ptr<Refiner>(const std::string & path, int n_threads, std::string * err)>;

    RefineStage(std::unique_ptr<Refiner> r, const RefineOptions & opt) : r_(std::move(r)), track_(*r_), opt_(opt) {}

    void prepare(const SeenText & seen);   // 读入新增的文字
    // 返回是否真的重排了
    bool refine(const SeenText & seen, const std::vector<std::string> & cands, const std::vector<char> & oov,
                std::vector<double> * scores);
    void forget() { track_.forget(); }
    void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) { r_->set_abort(flag, beats); }
    const MemoTrack::Counts & counts() const { return track_.counts(); }

private:
    bool run(const SeenText & seen, const std::vector<std::vector<int>> & words, std::vector<double> * out);

    std::unique_ptr<Refiner> r_;
    MemoTrack track_;
    RefineOptions opt_;
};

}  // namespace suzu
