// 双拼映射：把双拼按键串还原成全拼音节，供依赖全拼的模型功能（AI 候选生成、整句词图、模糊音判定）使用。
// 映射表不手写，而是对内置音节表执行方案自己的 speller/algebra 推出，和 Rime 编译出的拼写保持一致。
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "logic/shuangpin_schemes.h"

namespace suzu::logic {
class ConfigReader;
}

namespace suzu::logic::shuangpin {

// 输入串里的一个单元：两键一个音节；末尾（或隔音符前）落单的一键只确定声母，sylls 为空，prefix 是它能确定的拼音前缀
struct Unit {
    size_t start = 0, end = 0;          // 在原始输入中的字节区间
    std::vector<std::string> sylls;     // 可能的全拼音节，首个为默认读法
    std::string prefix;                 // 落单键的拼音前缀（如小鹤的 v → zh）
    bool partial() const { return sylls.empty(); }
};

class Scheme {
public:
    // 按方案标识取（见 shuangpin_schemes.h 的 kSchemes）；首次调用时推出映射表
    static const Scheme * get(std::string_view id);

    const SchemeDef & def() const { return def_; }
    // 方案按键是否包含分号（微软、搜狗、紫光把 ing 等韵母放在分号键上）
    bool uses_semicolon() const { return semicolon_; }
    bool is_key(char c) const { return (c >= 'a' && c <= 'z') || (semicolon_ && c == ';'); }

    // 两键编码对应的音节（默认读法在前）；不是合法编码时返回空
    const std::vector<std::string> * lookup(std::string_view code) const;
    // 一键的拼音前缀；推不出（以该键开头的编码没有公共前缀）时返回空串
    const std::string & key_prefix(char c) const;
    size_t code_count() const { return codes_.size(); }

    // 切分原始输入：只接受方案按键与隔音符（'）。有非法两键组合、大写字母或其他字符时返回空
    std::optional<std::vector<Unit>> split(std::string_view raw) const;
    // 还原成全拼，音节之间用隔音符隔开（词库切分会在隔音符处断开），如小鹤 nihk → ni'hao、nihv → ni'zh
    std::optional<std::string> to_full(std::string_view raw) const;

    struct Entry {
        std::string code;
        std::vector<std::string> sylls;
    };
    // 全部两键编码，按编码排序
    const std::vector<Entry> & entries() const { return codes_; }

    explicit Scheme(const SchemeDef & d);

private:
    const SchemeDef & def_;
    bool semicolon_ = false;
    std::vector<Entry> codes_;   // 按 code 排序
    std::string prefix_[128];
};

// 当前会话使用的双拼方案标识；全拼时返回空串。
// 认两种来源：编译后方案里的 suzu_shuangpin/compiled 标记（设置页写入），以及上游 double_pinyin* 方案名
std::string active_scheme(const std::string & schema_id, const ConfigReader & compiled);

// 一次重排里的双拼或九键状态（RerankFilter 用）：方案与这一键还原成的全拼，全拼时为空。
// 只有依赖全拼的模型功能（AI 生成、整句词图、模糊音判定）用还原后的拼音，模型打分与 Rime 查询照用原始输入；
// 中英混输与误触纠错按全拼键位建模，双拼和九键下都不做。
// 九键（logic/t9.h）优先于双拼：一串数字对应多种拼音，还原不出唯一的全拼，第一版不做 AI 生成和整句词图，只按模型打分重排
class InputView {
public:
    InputView(const std::string & schema_id, const ConfigReader & compiled, std::string_view input);
    explicit operator bool() const { return sp_ != nullptr || t9_; }
    bool t9() const { return t9_; }
    // 还原不出全拼（非法组合、推不出声母的落单键，以及九键）：这一键不做生成和词图，只按模型打分重排
    bool restore_failed() const { return t9_ || (sp_ && !full_); }
    // 交给生成与词图的拼音：全拼原样，双拼用还原后的全拼（音节间加隔音符）
    const std::string & gen_input(const std::string & input) const { return sp_ && full_ ? *full_ : input; }
    // 生成与词图的候选要逐音节对上：区段不能合并，字数等于音节数就说明每段恰好出一个字
    bool fits(std::string_view w) const;
    // 双拼按键串（字母、隔音符、空格，用分号的方案再加分号）
    bool keys(std::string_view s) const;
    // 判断编码长度用的按键串：分号键按字母算，code_pattern（默认两个字母起）照常判断
    std::string code_input(const std::string & input) const;
    // 模糊音判定：候选覆盖的按键 [start, end) 逐单元还原，读音落在单元的可能音节里（落单键按前缀）就不算模糊。
    // 切不开或单元数对不上时不判模糊，宁可少扣分。sy 是候选每个字的可能读音（v 已换成 u）
    bool fuzzy(size_t start, size_t end, std::string_view input, const std::vector<std::vector<std::string>> & sy) const;

private:
    const Scheme * sp_ = nullptr;
    bool t9_ = false;
    std::optional<std::string> full_;
    size_t units_ = 0;
};

// 内置音节表（来自白霜词库，去掉了词库错误条目），测试用
const std::vector<std::string> & syllables();

// 对一组音节执行 Rime 拼写运算（xform、derive、erase、xlit、abbrev），返回 拼写 → 来源音节。测试与映射表共用
std::vector<std::pair<std::string, std::vector<std::string>>> apply_algebra(const char * const * rules, size_t n,
                                                                            const std::vector<std::string> & sylls);

}  // namespace suzu::logic::shuangpin
