#pragma once

// json_reader 的 Value 之上的改写与写出。键的顺序照旧，新的键加在最后

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "../json_reader.h"

namespace suzu::appearance {

using render::json::Value;

Value Null();
Value Bool(bool v);
Value Number(double v);
Value String(std::string_view v);
Value Numbers(std::initializer_list<double> v);
Value Numbers(const std::vector<double>& v);
Value Strings(const std::vector<std::string>& v);
Value Array();
Value Object(std::vector<std::pair<std::string, Value>> fields = {});

Value* Find(Value& object, std::string_view key) noexcept;
Value* FindObject(Value& object, std::string_view key) noexcept;
const Value* FindObject(const Value* object, std::string_view key) noexcept;
Value& Set(Value& object, std::string_view key, Value v);
void Remove(Value& object, std::string_view key);

double NumberOf(const Value* object, std::string_view key, double fallback) noexcept;
std::string StringOf(const Value* object, std::string_view key, std::string_view fallback = {});
bool FlagOf(const Value* object, std::string_view key, bool fallback = false) noexcept;

// pretty 时每级缩进两格
std::string Write(const Value& v, bool pretty = false);

}  // namespace suzu::appearance
