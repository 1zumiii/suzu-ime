// 个人词对与纠错记忆（原 personal_pairs.lua）。
// 词对：前一个词 → 当前词 的使用次数（带时间衰减），记在用户目录的 recent_pairs.tsv
//   （每行：时间戳<Tab>前一个词<Tab>当前词），超出 90 天或 6000 条的旧记录移到归档。
// 纠错记忆：在“前一个词 + 输入的拼音”下用户选了哪个词，记在 recent_choices.tsv
//   （时间戳<Tab>前一个词<Tab>拼音<Tab>所选词<Tab>权重），180 天、4000 条。
// 基础词对表 personal_pairs_base.tsv（可选）：首行 #salt<Tab>设备盐，其后每行 词对哈希<Tab>次数，
//   哈希为 64 位 FNV-1a（盐 + 前词 + "\1" + 当前词），不衰减。
// 「前一个词」只在上一次上屏后 20 秒内有效；编辑键由处理器调 reset() 清掉。
// 所有会话共用一份（Lua 版是模块级状态），内部加锁。
#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "logic/yield_memory.h"

namespace suzu::logic {

class PersonalPairs {
public:
    // 只做一次；file_path 为 recent_pairs.tsv 的完整路径
    void init(const std::string & file_path);
    bool inited() const;

    struct Entry { double s = 0; int64_t t = 0; };
    // 记过一条之后撤回要用的原状。什么时候撤回由会话的总账决定（见 input/commit_ledger.h）
    struct Undo { std::string key, word, line; double w = 0; int64_t ts = 0; std::optional<Entry> before; Entry after; };

    // 上屏一个词：上一个词仍有效时记一条词对（no_pair 时不记），然后把当前词作为新的「前一个词」。返回记下的词对
    std::optional<Undo> record(const std::string & text, std::optional<int64_t> ts = std::nullopt, bool no_pair = false);
    // 记一次选择；w 为权重（选了非首位 2.0，首位 0.5）
    std::optional<Undo> record_choice(const std::string & prev, const std::string & input, const std::string & word, double w,
                                      std::optional<int64_t> ts = std::nullopt);

    // 选词那一刻调用：有前一个词时记选择；raw_top（引擎原来的首选）不为空时另记让位（见 yield_memory.h）
    struct Selection { std::optional<Undo> choice; std::optional<YieldMemory::Undo> yield; };
    Selection record_selection(const std::optional<std::string> & prev, const std::string & input, const std::string & word,
                          double w, const std::string & raw_top);
    std::optional<YieldRival> rival(const std::string & input, const std::string & top) const;

    // 退回记之前的值，文件里删掉那一行。之后又记过同一条时只退掉这一次的份。同一条不能退两回
    void revert(const Undo & pair);
    void revert(const Selection & s);

    std::optional<std::string> prev(std::optional<int64_t> now = std::nullopt) const;
    void reset();

    double eff(const std::string & prev, const std::string & word, std::optional<int64_t> now = std::nullopt) const;
    double choice_eff(const std::string & prev, const std::string & input, const std::string & word,
                      std::optional<int64_t> now = std::nullopt) const;

    // 测试用
    void reset_all();
    int load_base_for_test(const std::string & file);
    static uint64_t fnv(const std::string & s);

private:
    using Row = std::unordered_map<std::string, Entry>;
    static void bump(std::unordered_map<std::string, Row> & tbl, const std::string & key, const std::string & word,
                     double w, int64_t ts, double tau);
    int load_base(const std::string & file);
    void load_choices();
    double base_count(const std::string & prev, const std::string & word) const;
    static std::optional<Entry> lookup(const std::unordered_map<std::string, Row> & tbl, const std::string & key,
                                       const std::string & word);
    static void revert(std::unordered_map<std::string, Row> & tbl, const Undo & u, const std::string & path, double tau);

    mutable std::mutex mu_;
    bool inited_ = false;
    std::string path_, choice_path_;
    std::unordered_map<std::string, Row> tbl_;
    std::unordered_map<std::string, Row> choices_;   // 键：前词 + "\1" + 拼音
    std::unordered_map<uint64_t, double> base_;
    std::optional<std::string> base_salt_;
    std::optional<std::string> prev_text_;
    int64_t prev_ts_ = 0;
    YieldMemory yields_;
};

// 只记含中文、不含 Tab 与换行、不超过 8 个字的词
bool pairs_usable(const std::string & text);

}  // namespace suzu::logic
