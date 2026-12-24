// 选词通知里还原“这一次选了什么”（原 select_info.lua）。
// 用空格、数字键或点击把整段输入一次上屏时，librime 先上屏并清空组合，再通知选词：此时取不到所选候选，
// 输入也已是空串。这时用过滤器留下的 SelectInfo（拼音、各候选位次）和刚上屏的文字补全。
// 补全有三道限制：每个使用方（tag）只补一次；信息超过 10 秒不用；上屏文字必须是当时的候选之一
// （多段选词的最后一段：上屏文字以某个候选结尾）。
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "logic/candidate.h"
#include "logic/json.h"

namespace suzu::logic {

// 过滤器每次输出后留下的选词信息（原 _G.ai_select_info）
struct SelectInfo {
    std::string input;
    std::unordered_map<std::string, int> o;   // 原始顺序里的位次
    std::unordered_map<std::string, int> f;   // 最终顺序里的位次
    std::vector<std::string> f_order;         // f 的键按插入顺序（补全时按固定顺序找结尾）
    int n = 0;
    std::string s1 = "-", s2 = "-";
    std::string ft, of;                       // 最终首位、原首位
    std::string raw_top;                      // 让位之前的首位；首位不是排序得出的（置顶、映射）时为空
    // 回放字段 post_head：回填后由哪一步换了首位。置顶还原另见 rp.pinned。
    enum class PostHead { Unchanged = 0, Mixed = 1, Typo = 2 };
    PostHead post_head = PostHead::Unchanged;
    std::optional<double> mg;
    int gated = 0, mtop = 0;                  // mtop：模型首位（门控前）的原位次，-1 = 生成的候选，0 = 未知
    std::string bt;                           // 不用模型时的首位（λ=0 的统一排序）；空 = 本轮没走统一排序
    bool off = false;                         // 关 AI 的透传
    std::optional<JValue> rp;                 // 回放数据
    struct Nat { std::string t; int e = 0; };
    std::vector<Nat> nat;                     // rp.nat 的文字与终点（选错修正登记用）
    bool has_nat = false;
    int64_t t = 0;
    std::optional<std::string> prev;          // 上屏前的“前一个词”
    std::set<std::string> used;               // 已补全过的使用方
};

struct Selection {
    std::string text, type, input;
    int sel = 0;                              // 最终顺序里的位次，从 1 起
    std::shared_ptr<SelectInfo> info;         // 与这次选词对应的过滤器信息，可能为空
    bool whole = false;                       // 是否覆盖整个输入
    bool filled = false;                      // 是否为整段上屏时补全的
};

struct SelectQuery {
    std::optional<Cand> cand;                 // ctx:get_selected_candidate()
    std::string input;                        // ctx.input
    int selected_index = 0;                   // 最后一段的 selected_index
    std::optional<CommitRecord> last_commit;  // commit_history 的最后一条
};

std::optional<Selection> resolve_selection(const SelectQuery & q, const std::shared_ptr<SelectInfo> & info,
                                           const std::string & tag);

}  // namespace suzu::logic
