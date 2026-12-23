#pragma once

// 供 C++ 直接使用的共享外观配置，说明见 c_api.h

#include <string>
#include <string_view>
#include <unordered_map>

namespace suzu::appearance {

// 外观文件的版本。旧文件没有这个键
constexpr int kVersion = 2;

// 补全缺省项，收进范围，丢掉不认识的键，换算旧键。写坏的值取默认值。不是完整的 JSON 对象时返回 false
bool Normalize(std::string_view flat_json, std::string& out);

// 同上，但有一项越界或类型不对就整份拒绝，error 指明哪一项
bool Validate(std::string_view flat_json, std::string& out, std::string& error);

// 整理好的一份外观，按键取值。键不存在时为 0、false、空串
class Flat {
 public:
  bool Load(std::string_view flat_json);
  double Number(const std::string& key) const;
  bool Flag(const std::string& key) const;
  std::string Text(const std::string& key) const;

 private:
  struct Item {
    double number = 0.0;
    bool flag = false;
    std::string text;
  };
  const Item* Find(const std::string& key) const;
  std::unordered_map<std::string, Item> items_;
};

// method 见 c_api.h
std::string Call(std::string_view method, std::string_view args_json);

}  // namespace suzu::appearance
