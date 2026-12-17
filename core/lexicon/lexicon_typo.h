// 键盘误触纠错（单处邻键替换，或音节内相邻两字母打反）的词图扩展：在精确词图上加纠错音节边，生成纠错词与 Context 词。
// 纠错放在音节边上：每条纠错音节边自带音节编号、起止、编辑位置与代价，词典匹配真正消费了这条边，词才带上它的代价和来源；
// 精确词原样保留，同文同跨度时精确优先。
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "lexicon/lexicon.h"

namespace suzu {

// 固定 QWERTY 三排：qwertyuiop / asdfghjkl / zxcvbnm，横向偏移 0 / 0.25 / 0.75。
// 同排相邻（横距 1），或相邻排横距不超过 0.6 的不同字母互为邻键。
class Keyboard {
public:
    Keyboard();
    const std::string & neighbors(char c) const;   // 非 a~z 返回空串
    bool adjacent(char a, char b) const;

private:
    std::array<std::string, 26> nb_;
};

// 单次纠错代价（非负，写进 prior 时取负）
struct TypoCost {
    float base = 2.0f;           // 任一单处替换
    float first_letter = 1.0f;   // 替换的是音节首字母
    float tail_initial = 1.0f;   // 替换的是音节末字母，且输入里那个错字母不是 i/u/v（可作下一音节声母，易与简拼冲突）
};

// 纠错音节边：输入的 [begin, end) 换掉一个字母（或对调相邻两字母）后是音节 syl。同一跨度、同一目标音节的编辑位置唯一，无需合并。
struct TypoSyl {
    uint32_t begin = 0, end = 0;   // 清理掉隔音符后的偏移
    uint16_t syl = 0;              // Lexicon 的音节编号
    uint32_t pos = 0;              // 编辑位置（清理后的偏移）
    char typed = 0;                // 输入里的字母（按错的键）
    char truth = 0;                // 音节里的字母
    bool first = false;            // 动的是音节首字母
    bool tail_initial = false;     // 动的是音节末字母且错字母不是 i/u/v
    bool swap = false;             // 相邻两字母打反：pos 与 pos+1 对调（typed/truth 为 pos 处的输入与正确字母）
    bool old_ok = false;           // 符合旧 rime-suzu 规则（音节 >= 4 字母、不动首字母、末位只错成 i/u/v、错串不是任何音节的前缀）
    float cost = 0;                // 按当前模式算出的代价（旧规则模式为 0）
};

// 词边来源，与词图里的词一一对应
struct WordSource {
    enum Kind : uint8_t {
        Exact,     // 正式 build_lattice 的原样输出（零编辑路径只用这一类）
        Typo,      // 消费了一条纠错音节边
        Context,   // 精确读音，但只出现在含一次纠错的路径上（原词图里没有这个跨度或这个词）
    };
    Kind kind = Exact;
    int32_t typo = -1;   // Typo：TypoLattice::syls 的下标；Context 里 -2 表示声母兜底单字边
    float cost = 0;      // Typo：所消费边的代价；其余为 0
};

enum class TypoMode {
    None,      // 不加纠错边
    Old,       // 旧规则：只收 old_ok 的边，代价 0
    CostLe2,   // 只收代价 <= 2 的边（不动首字母、不是末位打成声母）
    NoTail,    // 去掉“末位打成声母”的边，其余照收
    CostLe3,   // 只收代价 <= 3 的边
    Cost,      // 全部纠错边，带代价
};
const char * typo_mode_name(TypoMode m);

struct TypoOptions {
    TypoMode mode = TypoMode::Cost;
    TypoCost cost;
    float prior_scale = 1.f;  // 只缩放扣分，召回和截断均使用原始代价
    size_t keep_typo = 7;         // 每个跨度至多保留的纠错词数（精确词不受影响）；0 = 不限
    bool typo_by_weight = true;   // 纠错词在跨度内的保留顺序：true = 按词频（与精确词一致，默认），false = 先按代价再按词频
    size_t keep_context = 7;      // 每个跨度至多保留的 Context 词数；0 = 不限
    int typo_visits = 1024;       // 纠错一轮 DFS 每个起点的访问上限（正式精确 DFS 是 256，不变）
    bool apply_prior = true;      // 把 -cost 写进 LatticeWord::prior（只写一次）
    // 音节内相邻两字母打反（如 zhnog → zhong）。只在输入的这一段既不是音节也不是任何音节的前缀时加边，
    // 两种读法都合法的（guo/gou、nie/nei）不纠；代价与替换同一套规则（动首字母、末位打成声母各加价）
    bool swap = true;
};

struct TypoStats {
    size_t typo_syls = 0;         // 生成的纠错音节边（模式过滤后）
    size_t typo_words = 0;        // 保留下来的纠错词
    size_t context_words = 0;     // 保留下来的 Context 词
    size_t exact_shadowed = 0;    // 同文同跨度已有精确词而丢弃的纠错 / Context 候选
    size_t typo_merged = 0;       // 同文同跨度多条纠错来源，保留代价最小的一条后丢弃的
    size_t capped_typo = 0;       // 超过 keep_typo 截掉的纠错词
    size_t capped_context = 0;    // 超过 keep_context 截掉的 Context 词
    size_t visit_cap_hits = 0;    // 纠错一轮 DFS 撞到访问上限的起点数
};

struct TypoLattice {
    Lattice lat;                                              // 可直接交给解码器
    std::vector<std::vector<std::vector<WordSource>>> src;    // 与 lat 平行
    std::vector<TypoSyl> syls;                                // 本输入的全部纠错音节边（模式过滤后）
    TypoStats stats;
    bool exact_empty = false;                                 // 正式词图为空（只能靠纠错覆盖）
};


}  // namespace suzu
