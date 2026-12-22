// 个人的拼写习惯：每一对模糊音、每个方向各有多常打错。
// 同一个人把 ing 打成 in 可能十次里有一次，把 an 打成 ang 却几乎没有，用统一的代价两头都不合适。
// 每次选词成功后按读音计数，代价取出错率的对数，与词频同一口径。没有数据时用通用的初值。
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "logic/spelling_rules.h"

namespace suzu::input {

using PairCosts = std::array<float, logic::spelling::kPairs>;   // 下标为 logic::spelling::Pair
const PairCosts & default_pair_costs();

// 一段编码是怎么打的：只含每个音节都打全、没有误触的部分
struct Typed {
    std::vector<std::string> syllables;     // 想打的读音
    std::vector<uint8_t> slips;             // 其中打错的，值为 Pair
    void add(const Typed & o);
};

class SpellingHabits {
public:
    // path 为空时只存在内存里。文件读不出来或是更新的版本写的，从头开始且不动它，返回 false
    bool open(const std::string & path);
    bool saved() const { return !unsaved_; }   // 没写成时为 false；每次改动都写整份，下一次会再试
    // enabled：方案里开着的模糊音（位为 Pair）；没开的不计数
    void learn(const Typed & t, uint32_t enabled, int times = 1);   // times 为 -1：撤回
    const PairCosts & costs() const { return costs_; }

private:
    struct Count { double tried = 0, slipped = 0; };
    void refresh(size_t pair);
    void save();

    std::array<Count, logic::spelling::kPairs> counts_{};
    PairCosts costs_ = default_pair_costs();
    std::string path_;
    bool unsaved_ = false;
};

}  // namespace suzu::input
