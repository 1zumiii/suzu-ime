#include "json_reader.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <unordered_set>

namespace suzu::render::json {
namespace {

constexpr int kMaxDepth = 32;
constexpr size_t kMaxValues = 200000;  // 每个值占的内存远大于文本，不能只靠文件大小限制

class Reader {
 public:
  Reader(std::string_view text, std::string& error, bool null_out_of_range) : s_(text), error_(error), null_out_of_range_(null_out_of_range) {}

  bool Document(Value& out) {
    if (!ReadValue(out, 0)) return false;
    SkipSpace();
    return i_ == s_.size() || Fail("trailing content");
  }

 private:
  bool Fail(const char* what) {
    if (error_.empty()) error_ = std::string("json: ") + what + " at byte " + std::to_string(i_);
    return false;
  }
  void SkipSpace() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
  }
  bool Eat(char c) {
    SkipSpace();
    if (i_ >= s_.size() || s_[i_] != c) return false;
    ++i_;
    return true;
  }
  bool Literal(std::string_view word) {
    if (s_.substr(i_, word.size()) != word) return Fail("unexpected token");
    i_ += word.size();
    return true;
  }

  bool ReadValue(Value& out, int depth) {
    if (depth > kMaxDepth) return Fail("nesting too deep");
    if (++values_ > kMaxValues) return Fail("too many values");
    SkipSpace();
    if (i_ >= s_.size()) return Fail("unexpected end");
    switch (s_[i_]) {
      case '{': return ReadObject(out, depth);
      case '[': return ReadArray(out, depth);
      case '"':
        out.kind = Value::Kind::kString;
        return ReadString(out.string);
      case 't':
        out.kind = Value::Kind::kBool;
        out.boolean = true;
        return Literal("true");
      case 'f':
        out.kind = Value::Kind::kBool;
        return Literal("false");
      case 'n': return Literal("null");
      default: return ReadNumber(out);
    }
  }

  bool ReadObject(Value& out, int depth) {
    out.kind = Value::Kind::kObject;
    ++i_;
    if (Eat('}')) return true;
    std::unordered_set<std::string> seen;  // 键多时才用，少的时候逐个比更快
    do {
      SkipSpace();
      std::string key;
      if (i_ >= s_.size() || s_[i_] != '"') return Fail("expected key");
      if (!ReadString(key)) return false;
      if (out.object.size() == 16) {
        for (const auto& kv : out.object) seen.insert(kv.first);
      }
      if (out.object.size() < 16 ? out.Find(key) != nullptr : !seen.insert(key).second) return Fail("duplicate key");
      if (!Eat(':')) return Fail("expected ':'");
      out.object.emplace_back(std::move(key), Value{});
      if (!ReadValue(out.object.back().second, depth + 1)) return false;
    } while (Eat(','));
    return Eat('}') || Fail("expected '}'");
  }

  bool ReadArray(Value& out, int depth) {
    out.kind = Value::Kind::kArray;
    ++i_;
    if (Eat(']')) return true;
    do {
      out.array.emplace_back();
      if (!ReadValue(out.array.back(), depth + 1)) return false;
    } while (Eat(','));
    return Eat(']') || Fail("expected ']'");
  }

  bool ReadNumber(Value& out) {
    const size_t start = i_;
    auto digits = [&] {
      const size_t b = i_;
      while (i_ < s_.size() && s_[i_] >= '0' && s_[i_] <= '9') ++i_;
      return i_ > b;
    };
    if (i_ < s_.size() && s_[i_] == '-') ++i_;
    if (!digits()) return Fail("unexpected token");
    if (i_ < s_.size() && s_[i_] == '.') {
      ++i_;
      if (!digits()) return Fail("bad number");
    }
    if (i_ < s_.size() && (s_[i_] == 'e' || s_[i_] == 'E')) {
      ++i_;
      if (i_ < s_.size() && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
      if (!digits()) return Fail("bad number");
    }
    out.kind = Value::Kind::kNumber;
    out.number = std::strtod(std::string(s_.substr(start, i_ - start)).c_str(), nullptr);
    if (std::isfinite(out.number)) return true;
    if (!null_out_of_range_) return Fail("number out of range");
    out = Value{};
    return true;
  }

  bool Hex4(uint32_t& out) {
    out = 0;
    for (int k = 0; k < 4; ++k, ++i_) {
      if (i_ >= s_.size()) return Fail("bad escape");
      const char c = s_[i_];
      uint32_t d = 0;
      if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
      else return Fail("bad escape");
      out = out * 16 + d;
    }
    return true;
  }

  static void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }

  bool ReadString(std::string& out) {
    ++i_;
    while (i_ < s_.size()) {
      const char c = s_[i_++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return Fail("control character in string");
      if (c != '\\') {
        out += c;
        continue;
      }
      if (i_ >= s_.size()) break;
      const char e = s_[i_++];
      switch (e) {
        case '"': case '\\': case '/': out += e; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t cp = 0;
          if (!Hex4(cp)) return false;
          if (cp >= 0xD800 && cp < 0xDC00) {
            uint32_t lo = 0;
            if (s_.substr(i_, 2) != "\\u") return Fail("bad surrogate");
            i_ += 2;
            if (!Hex4(lo)) return false;
            if (lo < 0xDC00 || lo > 0xDFFF) return Fail("bad surrogate");
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          } else if (cp >= 0xDC00 && cp < 0xE000) {
            return Fail("bad surrogate");
          }
          AppendUtf8(out, cp);
          break;
        }
        default: return Fail("bad escape");
      }
    }
    return Fail("unterminated string");
  }

  std::string_view s_;
  std::string& error_;
  const bool null_out_of_range_;
  size_t i_ = 0, values_ = 0;
};

}  // namespace

bool Parse(std::string_view text, Value& out, std::string& error, bool null_out_of_range) {
  out = Value{};
  error.clear();
  return Reader(text, error, null_out_of_range).Document(out);
}

}  // namespace suzu::render::json
