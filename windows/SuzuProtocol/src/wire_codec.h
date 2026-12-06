#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>

namespace suzu::win::protocol::detail {

class WireWriter {
 public:
  explicit WireWriter(std::vector<uint8_t>& out) : out_(out) {}

  void WriteU8(uint8_t v) { out_.push_back(v); }

  void WriteU16(uint16_t v) {
    out_.push_back(static_cast<uint8_t>(v & 0xFFu));
    out_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
  }

  void WriteU32(uint32_t v) {
    out_.push_back(static_cast<uint8_t>(v & 0xFFu));
    out_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
  }

  void WriteU64(uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      out_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
  }

  ErrorCode WriteString(std::string_view s) {
    if (s.size() > kMaxFramePayloadSize) {
      return ErrorCode::kFrameTooLarge;
    }
    WriteU32(static_cast<uint32_t>(s.size()));
    out_.insert(out_.end(),
                reinterpret_cast<const uint8_t*>(s.data()),
                reinterpret_cast<const uint8_t*>(s.data()) + s.size());
    return ErrorCode::kOk;
  }

 private:
  std::vector<uint8_t>& out_;
};

class WireReader {
 public:
  WireReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

  size_t Remaining() const noexcept { return size_ - pos_; }

  bool ReadU8(uint8_t& out) {
    if (Remaining() < 1) return false;
    out = data_[pos_++];
    return true;
  }

  bool ReadU16(uint16_t& out) {
    if (Remaining() < 2) return false;
    out = static_cast<uint16_t>(data_[pos_]) |
          (static_cast<uint16_t>(data_[pos_ + 1]) << 8);
    pos_ += 2;
    return true;
  }

  bool ReadU32(uint32_t& out) {
    if (Remaining() < 4) return false;
    out = static_cast<uint32_t>(data_[pos_]) |
          (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
          (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
          (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
    pos_ += 4;
    return true;
  }

  bool ReadU64(uint64_t& out) {
    if (Remaining() < 8) return false;
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
      value |= static_cast<uint64_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 8;
    out = value;
    return true;
  }

  bool ReadString(std::string& out) {
    uint32_t len = 0;
    if (!ReadU32(len)) return false;
    if (len > kMaxFramePayloadSize || len > Remaining()) return false;
    out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
    pos_ += len;
    return true;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t pos_ = 0;
};

}  // namespace suzu::win::protocol::detail
