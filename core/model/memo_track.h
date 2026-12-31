// 精排模型的记忆跟踪：把每次看到的“光标前文字”换算成对记忆的操作（续写、退回、改写、另起一段），同一段文字只读一次。
// 记忆只在内存里，跨输入框保留；停顿超过 kKeepSec 或调用 forget() 时清空。受限输入框的文字不该交到这里。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "model/refiner.h"

namespace suzu {

std::u32string utf8_to_u32(const std::string & s);   // 遇到不合法的字节时返回空

class MemoTrack {
public:
    static constexpr int64_t kKeepSec = 600;   // 与上文续接（ContextCarry）相同

    explicit MemoTrack(Refiner & r) : r_(r) {}

    // 对齐到 text，返回还没读入的编号，由调用方随候选一起交给 Refiner::score。
    // 那次 score 失败时须调用 forget()
    std::vector<int> sync(const std::u32string & text, int64_t now);
    void forget();

    struct Counts { uint64_t keep = 0, extend = 0, rewind = 0, rewrite = 0, fresh = 0, expire = 0, read = 0; };
    const Counts & counts() const { return n_; }

private:
    std::vector<int> take(const std::u32string & s, bool start);

    Refiner & r_;
    std::u32string cur_;        // 当前这一段（可能截掉了开头）
    bool cut_ = false;
    int64_t at_ = 0;
    std::unique_ptr<Refiner::Snapshot> before_;   // 当前这一段开始之前的记忆；空 = 当时没有内容
    Counts n_;
};

}  // namespace suzu
