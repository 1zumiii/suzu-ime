// 光标换词：光标点到已输入的文字上时，找出光标处可替换的同音词，用模型给替换后的整句打分并排序。
// 与 Android 的 SuzuFix 同一套规则（光标处开始和跨过光标的 1～4 字各段、整句分 = 左文接候选 + 候选接右文、
// 替换结果相同时只留范围小的、比原文低 8 分以上的不列但至少列 3 个、最多 8 个），词库查询改用引擎的词典索引，不经 Rime。
// 只用推理引擎，可在任意线程调用；打分每次至多等 budget_ms，整次可能要数百毫秒，不要在界面线程上调用。
#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace suzu {

class Engine;

struct SwapOption {
    std::string text;     // 替换成的词
    int start = 0;        // 替换范围（字数，按 Unicode 码位，相对传入的文字）
    int end = 0;
    double margin = 0;    // 替换后整句分比原文高多少（scored 为 false 时无意义）
    bool scored = false;
};

// text：光标附近的文字（UTF-8）；cursor：光标在其中的位置（字数，从 0 起）。alive 返回 false 时尽快放弃并返回空。
// deadline：整次查询的绝对期限，每次打分最多等 budget_ms 与剩余时间中小的那个；过期的打分按失败处理
std::vector<SwapOption> cursor_swap_offer(Engine & engine, const std::string & text, int cursor, double budget_ms,
                                          const std::function<bool()> & alive,
                                          std::chrono::steady_clock::time_point deadline =
                                              std::chrono::steady_clock::time_point::max());

}  // namespace suzu
