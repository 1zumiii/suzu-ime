// 上屏的总账：光标前面连着的几次上屏，从旧到新。用户删字时由它判定哪几次不算数，规则只写在这里：
//   - 一次上屏的字删掉了哪怕一个，这次就不算数；接着删到更前面的，更前面的也不算数。
//   - 第一下要在最近一次上屏后的时限内，接着的每一下要在上一下后的时限内。
//   - 带修饰键删一个词时，前端说不清删了几个字，按那次上屏的最后一段算。
//   - 光标动过、选中过文字或直接打进应用，前面是什么就不清楚了，全部放下，学过的留着。
// 只管判定。学了什么、怎么退回，由各存储自己记。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace suzu::input {

enum class HostEdit { Backspace, Word, Delete, Other };   // 退格、往前删一个词、往后删、其余编辑或光标移动

int code_points(const std::string & s);

class CommitLedger {
public:
    // pieces：各段依次有几个字
    void add(uint64_t id, std::vector<int> pieces, int64_t now);
    void tail(int chars);                        // 同一次上屏里跟在后面的标点、数字：删掉它们不算动到词
    void drop(uint64_t id);                      // 宿主没收下，光标前并没有它
    void clear() { commits_.clear(); }
    // 返回这一下起不算数的上屏，从新到旧，每次只报一回。limit 为 0：不撤回
    std::vector<uint64_t> edit(HostEdit kind, int count, int64_t now, int64_t limit);

private:
    struct Commit { uint64_t id; std::vector<int> pieces; int tail = 0; bool revoked = false; };
    std::vector<Commit> commits_;
    int64_t at_ = 0;                             // 最近一次上屏或删除的时刻
};

}  // namespace suzu::input
