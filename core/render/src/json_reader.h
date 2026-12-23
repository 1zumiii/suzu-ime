#pragma once

// 只读、严格的小型 JSON 解析（主题与 glTF 用）。重复键、超深嵌套、尾随内容均视为错误。

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace suzu::render::json {

struct Value {
  enum class Kind { kNull, kBool, kNumber, kString, kArray, kObject };
  Kind kind = Kind::kNull;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Value> array;
  std::vector<std::pair<std::string, Value>> object;

  bool Is(Kind k) const noexcept { return kind == k; }
  const Value* Find(std::string_view key) const noexcept {
    for (const auto& kv : object) {
      if (kv.first == key) return &kv.second;
    }
    return nullptr;
  }
};

// null_out_of_range：超出 double 范围的数读成 null，而不是整份拒绝（外观文件里一个坏值只影响它自己）
bool Parse(std::string_view text, Value& out, std::string& error, bool null_out_of_range = false);

}  // namespace suzu::render::json
