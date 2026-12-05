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
    virtual std::string user_dir() const = 0;
    virtual std::string shared_dir() const = 0;
    virtual bool is_weasel() const { return false; }
    // ReverseDb("build/<dict>.reverse.bin"):lookup(ch)；打不开或查不到返回空
    virtual std::optional<std::string> reverse_lookup(const std::string & dict, const std::string & ch) = 0;
    // script_translator@translator 的 query；最多取 max_scan 个候选（end 为覆盖到的字节位置）。
    // 没有段（Current 时组合为空）或翻译器不可用时返回空，ok 为 false
    virtual std::vector<Cand> query(const std::string & input, QuerySegment seg, int max_scan, bool & ok) = 0;
};

}  // namespace suzu::logic
