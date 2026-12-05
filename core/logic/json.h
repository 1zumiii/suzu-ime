// 本机记录文件用的最小 JSON 编码（原 rerank_json.lua）。
// 输出与 Lua 版逐字节一致：对象的键按字节序排列，浮点数用 %.6g，NaN 与无穷写 null，
// 控制字符除 \n \r \t 外写成 \u00XX。空对象与空数组都写成 []（Lua 里两者是同一个空表）。
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace suzu::logic {

class JValue {
public:
    enum class Kind { Null, Bool, Int, Num, Str, Arr, Obj };
    JValue() = default;
    static JValue null() { return {}; }
    static JValue boolean(bool b) { JValue v; v.kind_ = Kind::Bool; v.b_ = b; return v; }
    static JValue integer(int64_t i) { JValue v; v.kind_ = Kind::Int; v.i_ = i; return v; }
    static JValue number(double d) { JValue v; v.kind_ = Kind::Num; v.d_ = d; return v; }
    static JValue str(std::string s) { JValue v; v.kind_ = Kind::Str; v.s_ = std::move(s); return v; }
    static JValue array() { JValue v; v.kind_ = Kind::Arr; return v; }
    static JValue object() { JValue v; v.kind_ = Kind::Obj; return v; }

    Kind kind() const { return kind_; }
    bool is_null() const { return kind_ == Kind::Null; }

    // 数组追加；对象赋值（值为 null 时不写入，与 Lua 表里 nil 不占键一致）
    JValue & push(JValue v);
    JValue & set(const std::string & key, JValue v);
    const JValue * get(const std::string & key) const;
    size_t size() const;

    std::string encode() const;
    void encode_to(std::string & out) const;

private:
    Kind kind_ = Kind::Null;
    bool b_ = false;
    int64_t i_ = 0;
    double d_ = 0;
    std::string s_;
    std::vector<JValue> arr_;
    std::map<std::string, JValue> obj_;
};

void json_escape_to(const std::string & s, std::string & out);

}  // namespace suzu::logic
