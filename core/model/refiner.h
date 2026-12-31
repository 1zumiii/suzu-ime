// 精排模型：现役组合打完分后，前几名接近时再比较一次。它自己记着读过的文字，每次只读新增的部分。
// 上层（MemoTrack）决定读什么、退回多少、何时清空；实现只管推理。只在引擎的工作线程上使用，不加锁。
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace suzu {

class Refiner {
public:
    static constexpr int kUnknown = 1, kStart = 2;   // 不认识的字；一段文字的开头
    // 记忆的一份存档，内容由实现定义。只能交回给产生它的同一个实例
    struct Snapshot { virtual ~Snapshot() = default; };

    virtual ~Refiner() = default;

    // 一个字（UTF-8）的编号，词表里没有时为 kUnknown
    virtual int id(std::string_view ch) const = 0;

    // ---- 记忆
    virtual void clear() = 0;
    virtual long size() const = 0;       // 记忆里的编号个数，含 kStart
    virtual int undoable() const = 0;    // 现在最多能退回几个编号
    virtual bool rewind(int n) = 0;      // 退掉最后 n 个。超出 undoable() 时返回 false，记忆不变
    // 读入 ids，再给各候选打分（候选各字对数概率之和，自然对数）。words 为空时只读入，scores 可为空指针。
    // 候选不进入记忆。含 kUnknown 或为空的候选记 -1e9。
    // 返回 false：被取消或出错。此时记忆的内容不确定，调用方会 clear() 后重来
    virtual bool score(const std::vector<int> & ids, const std::vector<std::vector<int>> & words,
                       std::vector<double> * scores) = 0;
    virtual void maintain() {}           // 空闲时调用：提前做整理，免得落在按键上。不改变之后的分数
    // 存档与恢复。两者之后 undoable() 可以变小；恢复后的分数须与存档时一致
    virtual std::unique_ptr<Snapshot> save() = 0;
    virtual bool load(const Snapshot & s) = 0;

    // flag 变为 true 时尽快停下并让 score 返回 false；beats 在计算推进时累加，供卡死检测
    virtual void set_abort(const std::atomic<bool> * flag, std::atomic<uint64_t> * beats) = 0;
    virtual std::string gpu_note() const { return {}; }   // 见 infer::Session
};

// 读权重文件。gpu：有显卡且实测更快时改用显卡（SUZU_VULKAN 构建），结果逐位相同。失败返回空，err 写明原因
std::unique_ptr<Refiner> load_refiner(const std::string & path, int n_threads, bool gpu, std::string * err);

}  // namespace suzu
