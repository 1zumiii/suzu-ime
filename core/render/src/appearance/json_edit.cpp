#include "json_edit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace suzu::appearance {
namespace {

void Quote(std::string_view s, std::string& out) {
  out += '"';
  for (const char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
          out += buf;
        } else {
          out += c;
        }
    }
  }
  out += '"';
}

// 能读回同一个数的最短写法
std::string Text(double v) {
  char buf[40];
  if (v == std::floor(v) && std::fabs(v) < 1e15) {
    std::snprintf(buf, sizeof(buf), "%.0f", v == 0.0 ? 0.0 : v);
    return buf;
  }
  for (const int digits : {6, 10, 15, 17}) {
    std::snprintf(buf, sizeof(buf), "%.*g", digits, v);
    if (std::strtod(buf, nullptr) == v) break;
  }
  return buf;
}

void WriteTo(const Value& v, int indent, std::string& out) {
  auto line = [&](int level) {
    if (indent < 0) return;
    out += '\n';
    out.append(static_cast<size_t>(level) * 2, ' ');
  };
  const int next = indent < 0 ? -1 : indent + 1;
  switch (v.kind) {
    case Value::Kind::kNull: out += "null"; break;
    case Value::Kind::kBool: out += v.boolean ? "true" : "false"; break;
    case Value::Kind::kNumber: out += Text(v.number); break;
    case Value::Kind::kString: Quote(v.string, out); break;
    case Value::Kind::kArray: {
      out += '[';
      // 全是数的数组写在一行里
      const bool flat = std::all_of(v.array.begin(), v.array.end(), [](const Value& i) { return !i.Is(Value::Kind::kObject) && !i.Is(Value::Kind::kArray); });
      for (size_t i = 0; i < v.array.size(); ++i) {
        if (i > 0) out += flat && indent >= 0 ? ", " : ",";
        if (!flat) line(next);
        WriteTo(v.array[i], next, out);
      }
      if (!flat && !v.array.empty()) line(indent);
      out += ']';
      break;
    }
    case Value::Kind::kObject: {
      out += '{';
      for (size_t i = 0; i < v.object.size(); ++i) {
        if (i > 0) out += ',';
        line(next);
        Quote(v.object[i].first, out);
        out += indent < 0 ? ":" : ": ";
        WriteTo(v.object[i].second, next, out);
      }
      if (!v.object.empty()) line(indent);
      out += '}';
      break;
    }
  }
}

}  // namespace

Value Null() { return Value{}; }
Value Bool(bool v) {
  Value o;
  o.kind = Value::Kind::kBool;
  o.boolean = v;
  return o;
}
Value Number(double v) {
  Value o;
  o.kind = Value::Kind::kNumber;
  o.number = std::isfinite(v) ? v : 0.0;
  return o;
}
Value String(std::string_view v) {
  Value o;
  o.kind = Value::Kind::kString;
  o.string = v;
  return o;
}
Value Array() {
  Value o;
  o.kind = Value::Kind::kArray;
  return o;
}
Value Numbers(const std::vector<double>& v) {
  Value o = Array();
  for (const double n : v) o.array.push_back(Number(n));
  return o;
}
Value Numbers(std::initializer_list<double> v) { return Numbers(std::vector<double>(v)); }
Value Strings(const std::vector<std::string>& v) {
  Value o = Array();
  for (const std::string& s : v) o.array.push_back(String(s));
  return o;
}
Value Object(std::vector<std::pair<std::string, Value>> fields) {
  Value o;
  o.kind = Value::Kind::kObject;
  o.object = std::move(fields);
  return o;
}

Value* Find(Value& object, std::string_view key) noexcept { return const_cast<Value*>(static_cast<const Value&>(object).Find(key)); }
const Value* FindObject(const Value* object, std::string_view key) noexcept {
  const Value* v = object != nullptr ? object->Find(key) : nullptr;
  return v != nullptr && v->Is(Value::Kind::kObject) ? v : nullptr;
}
Value* FindObject(Value& object, std::string_view key) noexcept { return const_cast<Value*>(FindObject(static_cast<const Value*>(&object), key)); }

Value& Set(Value& object, std::string_view key, Value v) {
  if (Value* old = Find(object, key)) return *old = std::move(v);
  object.object.emplace_back(std::string(key), std::move(v));
  return object.object.back().second;
}
void Remove(Value& object, std::string_view key) {
  auto& o = object.object;
  o.erase(std::remove_if(o.begin(), o.end(), [&](const auto& kv) { return kv.first == key; }), o.end());
}

double NumberOf(const Value* object, std::string_view key, double fallback) noexcept {
  const Value* v = object != nullptr ? object->Find(key) : nullptr;
  return v != nullptr && v->Is(Value::Kind::kNumber) ? v->number : fallback;
}
std::string StringOf(const Value* object, std::string_view key, std::string_view fallback) {
  const Value* v = object != nullptr ? object->Find(key) : nullptr;
  return v != nullptr && v->Is(Value::Kind::kString) ? v->string : std::string(fallback);
}
bool FlagOf(const Value* object, std::string_view key, bool fallback) noexcept {
  const Value* v = object != nullptr ? object->Find(key) : nullptr;
  return v != nullptr && v->Is(Value::Kind::kBool) ? v->boolean : fallback;
}

std::string Write(const Value& v, bool pretty) {
  std::string out;
  WriteTo(v, pretty ? 0 : -1, out);
  return out;
}

}  // namespace suzu::appearance
