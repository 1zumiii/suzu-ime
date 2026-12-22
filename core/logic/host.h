// 业务层看到的 Rime 会话：选项、配置、上屏记录、反查库与翻译器查询。适配层用 librime 实现，测试用假实现。
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "logic/candidate.h"

namespace suzu::logic {

class ConfigReader {
public:
    virtual ~ConfigReader() = default;
    virtual std::optional<bool> get_bool(const std::string & key) const = 0;
    virtual std::optional<int> get_int(const std::string & key) const = 0;
    virtual std::optional<double> get_double(const std::string & key) const = 0;
    virtual std::optional<std::string> get_string(const std::string & key) const = 0;
    // 列表项（标量）；不是列表或不存在时返回空。方案工具用（置顶词、降权英文词等）
    virtual std::vector<std::string> get_list(const std::string & key) const { (void)key; return {}; }
    // 映射的键，按配置里的顺序；不是映射或不存在时返回空
    virtual std::vector<std::string> get_keys(const std::string & key) const { (void)key; return {}; }
};

// 翻译器查询用的段：Current 取组合的最后一段（第二阶段），Abc 为 [0, 输入长度) 且标签为 abc
enum class QuerySegment { Current, Abc };

class SessionHost {
public:
    virtual ~SessionHost() = default;
    virtual std::string schema_id() const = 0;
    virtual const ConfigReader & config() const = 0;
    virtual bool get_option(const std::string & name) const = 0;
    virtual void set_option(const std::string & name, bool value) = 0;
    virtual void set_property(const std::string & name, const std::string & value) = 0;
    virtual std::string input() const = 0;
    virtual std::vector<CommitRecord> commit_history() const = 0;
    virtual std::optional<std::string> commit_text() const = 0;   // ctx:get_commit_text()
    // 分段选词时，组合里当前段之前已经选定、还没上屏的文字。没有分段时为空
    virtual std::string confirmed_text() const { return {}; }
    virtual std::string user_dir() const = 0;
    virtual std::string shared_dir() const = 0;
    virtual bool is_weasel() const { return false; }
    // ReverseDb("build/<dict>.reverse.bin"):lookup(ch)；打不开或查不到返回空
    virtual std::optional<std::string> reverse_lookup(const std::string & dict, const std::string & ch) = 0;
    // script_translator@translator 的 query；最多取 max_scan 个候选（end 为覆盖到的字节位置）。
    // 没有段（Current 时组合为空）或翻译器不可用时返回空，ok 为 false
    virtual std::vector<Cand> query(const std::string & input, QuerySegment seg, int max_scan, bool & ok) = 0;
    // 当前编码打成 text 的基础分（见 Cand::base）；用 Rime 时没有
    virtual std::optional<BaseScore> base_score(const std::string & text) { (void)text; return std::nullopt; }
    // 按指定方案词典（如 radical_pinyin）以编码前缀查词，返回匹配词条的文字列表（最多 limit 条）
    virtual std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                                       const std::string & code,
                                                       int limit) {
        (void)schema;
        (void)code;
        (void)limit;
        return {};
    }

    // 精确二字词反查（造词工坊可逆模板用）：传入明确的音节边界 syl1、syl2，
    // 仅返回整段、精确匹配且实际读音核验通过的二字词库词或用户词。
    // weight 为同一词典下的可比词频权重；无可靠词典权重（如用户词或词典未提供）时为 nullopt。
    struct ExactDictEntry {
        std::string text;
        std::optional<double> weight;
        bool is_user = false;
        bool reading_verified = false;
    };
    virtual std::vector<ExactDictEntry> lookup_exact_phrase(const std::string & syl1,
                                                            const std::string & syl2,
                                                            int limit) {
        (void)syl1;
        (void)syl2;
        (void)limit;
        return {};
    }
};

}  // namespace suzu::logic
