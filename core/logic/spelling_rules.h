// 拼写规则：对一组音节依次执行 xform、derive、fuzz、abbrev、erase、xlit，得到“拼写 → 可能的音节”。
// 规则写法与 Rime 的 speller/algebra 相同。全拼、双拼、九键、模糊音、误触容错都用它表达。
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace suzu::logic::spelling {

// 模糊音的每一对、每个方向。写作 想打的_打成的
enum class Pair : uint8_t { Zh_Z, Ch_C, Sh_S, Z_Zh, C_Ch, S_Sh, Ang_An, Eng_En, Ing_In, An_Ang, En_Eng, In_Ing, N_L, L_N, R_L, L_R, F_H, H_F };
inline constexpr size_t kPairs = 18;
const char * name(Pair p);
bool shorter(Pair p);                          // 少打了一个字母的
uint32_t possible(const std::string & syllable);   // 这个音节可能发生哪几种，位为 Pair

// 一个拼写怎样得到这个音节：各类改动的次数。全为 0 表示就是这个音节（u/v 两种写法也算）
struct Source {
    uint16_t syllable = 0;
    uint8_t fuzzy = 0, typo = 0, abbrev = 0;
    uint32_t pairs = 0;   // fuzzy 里认得出的各对，位为 Pair
    bool exact() const { return !fuzzy && !typo && !abbrev; }
};

using Table = std::map<std::string, std::vector<Source>>;   // 每个拼写的来源按音节编号排列，不重复

// typo_rules：derive 里既不是 u/v 互写、也不是模糊音对的规则，算误触（true）还是另一种正常写法（false，双拼与九键）。
// 认不出的规则跳过，原文记进 skipped
Table compile(const std::vector<std::string> & rules, const std::vector<std::string> & syllables, bool typo_rules,
              std::vector<std::string> * skipped = nullptr);

}  // namespace suzu::logic::spelling
