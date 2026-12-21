#include "suzu/render/comment.h"

#include <cstdint>

namespace suzu::render {
namespace {

// 严格按 UTF-8 规则解码；遇到非法字节序列时返回 raw_len=1 且 valid=false，供调用方原样保留字节不转乱码。
bool DecodeUtf8Strict(std::string_view s, size_t& pos, uint32_t& cp, size_t& raw_len) noexcept {
  if (pos >= s.size()) return false;
  const uint8_t b0 = static_cast<uint8_t>(s[pos]);
  if (b0 < 0x80) {
    cp = b0;
    raw_len = 1;
    pos += 1;
    return true;
  }
  if ((b0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
    const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
    if ((b1 & 0xC0) == 0x80) {
      const uint32_t v = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
      if (v >= 0x80) {
        cp = v;
        raw_len = 2;
        pos += 2;
        return true;
      }
    }
  } else if ((b0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
    const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
    const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
    if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
      const uint32_t v = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
      if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) {
        cp = v;
        raw_len = 3;
        pos += 3;
        return true;
      }
    }
  } else if ((b0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
    const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
    const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
    const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
    if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
      const uint32_t v =
          ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
      if (v >= 0x10000 && v <= 0x10FFFF) {
        cp = v;
        raw_len = 4;
        pos += 4;
        return true;
      }
    }
  }
  // 非法 UTF-8 字节：保持原字节，不编成错误多字节序列
  cp = 0xFFFFFFFFu;
  raw_len = 1;
  pos += 1;
  return true;
}

std::string TrimSpaces(std::string_view s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
  return std::string(s.substr(a, b - a));
}

bool IsBuiltInMark(uint32_t cp) noexcept {
  return cp == 0x25C7 || cp == 0x25C8 || cp == 0x2756;  // ◇ ◈ ❖
}

}  // namespace

CommentParts SplitCommentUtf8(std::string_view comment,
                              bool show_text,
                              bool show_badge,
                              const std::vector<std::string>& custom_marks) {
  CommentParts out;
  if (comment.empty() || (!show_text && !show_badge)) return out;

  std::string rest(comment);
  std::string marks;
  constexpr std::string_view kFe0e = "\xEF\xB8\x8E";

  for (const std::string& m : custom_marks) {
    if (m.empty()) continue;
    size_t pos = 0;
    while ((pos = rest.find(m, pos)) != std::string::npos) {
      size_t len = m.size();
      // 自定义标志后紧跟 U+FE0E 时一并归入标志段，避免文字末尾残留不可见字符
      if (pos + len + kFe0e.size() <= rest.size() &&
          rest.compare(pos + len, kFe0e.size(), kFe0e) == 0) {
        len += kFe0e.size();
      }
      if (!marks.empty()) marks.push_back(' ');
      marks.append(rest, pos, len);
      rest.replace(pos, len, " ");
      pos += 1;
    }
  }

  std::string words;
  size_t i = 0;
  uint32_t cp = 0;
  size_t raw_len = 0;
  bool pending_mark = false;
  while (i < rest.size()) {
    const size_t start = i;
    if (!DecodeUtf8Strict(rest, i, cp, raw_len)) break;
    const std::string_view slice(rest.data() + start, raw_len);
    if (cp != 0xFFFFFFFFu && IsBuiltInMark(cp)) {
      marks.append(slice.data(), slice.size());
      pending_mark = true;
    } else if (cp == 0xFE0E && pending_mark) {
      marks.append(slice.data(), slice.size());
    } else {
      // 合法普通字符与非法 UTF-8 字节均原样保留
      words.append(slice.data(), slice.size());
      pending_mark = false;
    }
  }

  if (show_text) out.text = TrimSpaces(words);
  if (show_badge) out.marks = TrimSpaces(marks);
  return out;
}

}  // namespace suzu::render
