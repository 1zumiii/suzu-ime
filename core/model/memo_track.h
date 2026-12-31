// 精排模型的记忆跟踪：把每次看到的“光标前文字”换算成对记忆的操作（续写、退回、改写、另起一段），同一段文字只读一次。
// sync 只登记要读什么，不计算；read 分小段读入，调用方可以在两段之间去做别的事。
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

    void sync(const std::u32string & text, int64_t now);   // 对齐到 text，要新读的排进队里
    size_t pending() const { return queue_.size(); }
    bool read(size_t max);   // 至多读入 max 个编号；失败时记忆已清空，返回 false
    // 读到只差当前这一段的结尾，剩下的编号交给调用方随候选一起算（那次 score 失败时须调用 forget()）
    bool take_rest(std::vector<int> * rest);
    void forget();

    struct Counts { uint64_t keep = 0, extend = 0, rewind = 0, rewrite = 0, fresh = 0, expire = 0, read = 0; };
    const Counts & counts() const { return n_; }

private:
    static constexpr size_t kNone = (size_t)-1;
    void take(const std::u32string & s, bool start);

    Refiner & r_;
    std::vector<int> queue_;    // 排队等着读的编号
    size_t mark_ = kNone;       // 当前这一段从队里哪个位置开始，读到那里时先存档；kNone：已经开始读了，或前面没有内容
    std::u32string cur_;        // 当前这一段（可能截掉了开头），包括还没读的
    bool cut_ = false;
    int64_t at_ = 0;
    std::unique_ptr<Refiner::Snapshot> before_;   // 当前这一段开始之前的记忆；空 = 当时没有内容
    Counts n_;
};

}  // namespace suzu
