#include <suzu/win/protocol/frame.h>

#include <algorithm>
#include <cstring>

#include "wire_codec.h"

namespace suzu::win::protocol {

ErrorCode EncodeFrame(uint16_t message_type,
                      uint32_t request_id,
                      const std::vector<uint8_t>& payload,
                      std::vector<uint8_t>& out_bytes) {
  if (payload.size() > kMaxFramePayloadSize) {
    return ErrorCode::kFrameTooLarge;
  }
  out_bytes.clear();
  out_bytes.reserve(kFrameHeaderSize + payload.size());
  out_bytes.insert(out_bytes.end(), kFrameMagic.begin(), kFrameMagic.end());

  detail::WireWriter writer(out_bytes);
  writer.WriteU16(kFrameFormatVersion);
  writer.WriteU16(message_type);
  writer.WriteU32(static_cast<uint32_t>(payload.size()));
  writer.WriteU32(request_id);
  out_bytes.insert(out_bytes.end(), payload.begin(), payload.end());
  return ErrorCode::kOk;
}

ErrorCode DecodeFrameHeader(const uint8_t* data,
                            size_t size,
                            FrameHeader& out_header) {
  if (data == nullptr || size < kFrameHeaderSize) {
    return ErrorCode::kMalformedPayload;
  }
  if (std::memcmp(data, kFrameMagic.data(), kFrameMagic.size()) != 0) {
    return ErrorCode::kBadMagic;
  }
  detail::WireReader reader(data + kFrameMagic.size(),
                            kFrameHeaderSize - kFrameMagic.size());
  FrameHeader header;
  if (!reader.ReadU16(header.frame_version) ||
      !reader.ReadU16(header.message_type) ||
      !reader.ReadU32(header.payload_size) ||
      !reader.ReadU32(header.request_id)) {
    return ErrorCode::kMalformedPayload;
  }
  if (header.frame_version != kFrameFormatVersion) {
    return ErrorCode::kUnsupportedFrameVersion;
  }
  if (header.payload_size > kMaxFramePayloadSize) {
    return ErrorCode::kFrameTooLarge;
  }
  out_header = header;
  return ErrorCode::kOk;
}

ErrorCode FrameDecoder::Feed(const uint8_t* data, size_t size) {
  if (failed_) {
    return failure_code_;
  }
  if (size == 0) {
    return ErrorCode::kOk;
  }
  if (data == nullptr) {
    failed_ = true;
    failure_code_ = ErrorCode::kMalformedPayload;
    return failure_code_;
  }

  size_t offset = 0;
  while (offset < size) {
    if (!pending_header_.has_value()) {
      const size_t need_hdr = kFrameHeaderSize - buffer_.size();
      const size_t take = std::min(need_hdr, size - offset);
      buffer_.insert(buffer_.end(), data + offset, data + offset + take);
      offset += take;
      if (buffer_.size() < kFrameHeaderSize) {
        return ErrorCode::kOk;
      }
      FrameHeader header;
      const ErrorCode err =
          DecodeFrameHeader(buffer_.data(), buffer_.size(), header);
      if (err != ErrorCode::kOk) {
        failed_ = true;
        failure_code_ = err;
        buffer_.clear();
        return failure_code_;
      }
      pending_header_ = header;
      buffer_.reserve(kFrameHeaderSize + header.payload_size);
    }

    const size_t total_frame_size =
        kFrameHeaderSize + static_cast<size_t>(pending_header_->payload_size);
    if (buffer_.size() < total_frame_size) {
      const size_t need_payload = total_frame_size - buffer_.size();
      const size_t take = std::min(need_payload, size - offset);
      buffer_.insert(buffer_.end(), data + offset, data + offset + take);
      offset += take;
    } else {
      // Additional bytes belong to subsequent frames; keep in buffer_ bounded
      // by max frame size per chunk until PopFrame consumes the current frame.
      const size_t remaining = size - offset;
      if (buffer_.size() + remaining > (kFrameHeaderSize + kMaxFramePayloadSize) * 4u) {
        failed_ = true;
        failure_code_ = ErrorCode::kFrameTooLarge;
        return failure_code_;
      }
      buffer_.insert(buffer_.end(), data + offset, data + size);
      offset = size;
    }
  }

  return ErrorCode::kOk;
}

std::optional<Frame> FrameDecoder::PopFrame() {
  if (failed_) {
    return std::nullopt;
  }
  if (!pending_header_.has_value()) {
    if (buffer_.size() < kFrameHeaderSize) {
      return std::nullopt;
    }
    FrameHeader header;
    const ErrorCode err =
        DecodeFrameHeader(buffer_.data(), buffer_.size(), header);
    if (err != ErrorCode::kOk) {
      failed_ = true;
      failure_code_ = err;
      buffer_.clear();
      return std::nullopt;
    }
    pending_header_ = header;
  }

  const size_t total_frame_size =
      kFrameHeaderSize + static_cast<size_t>(pending_header_->payload_size);
  if (buffer_.size() < total_frame_size) {
    return std::nullopt;
  }

  Frame frame;
  frame.header = *pending_header_;
  frame.payload.assign(buffer_.begin() + kFrameHeaderSize,
                       buffer_.begin() + total_frame_size);

  buffer_.erase(buffer_.begin(), buffer_.begin() + total_frame_size);
  pending_header_.reset();

  // Eagerly validate next frame header if already buffered so errors surface promptly.
  if (buffer_.size() >= kFrameHeaderSize) {
    FrameHeader next_header;
    const ErrorCode err =
        DecodeFrameHeader(buffer_.data(), buffer_.size(), next_header);
    if (err != ErrorCode::kOk) {
      failed_ = true;
      failure_code_ = err;
      buffer_.clear();
    } else {
      pending_header_ = next_header;
    }
  }

  return frame;
}

void FrameDecoder::Reset() {
  buffer_.clear();
  pending_header_.reset();
  failed_ = false;
  failure_code_ = ErrorCode::kOk;
}

}  // namespace suzu::win::protocol
