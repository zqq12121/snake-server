#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "protocol/messages.h"

namespace snake {

class Buffer;

enum class DecodeStatus {
  kOk,
  kIncomplete,
  kInvalid,
};

class ByteWriter {
 public:
  ByteWriter() = default;
  explicit ByteWriter(size_t reserve_bytes) { data_.reserve(reserve_bytes); }

  void writeU8(uint8_t v);
  void writeU16(uint16_t v);
  void writeU32(uint32_t v);
  void writeU64(uint64_t v);
  void writeString(const std::string& s);

  const std::vector<uint8_t>& data() const { return data_; }
  std::vector<uint8_t>& mutableData() { return data_; }
  size_t size() const { return data_.size(); }

 private:
  std::vector<uint8_t> data_;
};

class ByteReader {
 public:
  ByteReader(const uint8_t* data, size_t len) : data_(data), len_(len) {}
  explicit ByteReader(const std::vector<uint8_t>& vec) : data_(vec.data()), len_(vec.size()) {}

  bool readU8(uint8_t& out);
  bool readU16(uint16_t& out);
  bool readU32(uint32_t& out);
  bool readU64(uint64_t& out);
  bool readString(std::string& out, size_t max_len = 256);

  size_t remaining() const { return len_ - pos_; }

 private:
  const uint8_t* data_;
  size_t len_;
  size_t pos_{0};
};

class Codec {
 public:
  // Encodes a framed binary message:
  // [2B magic][2B msg_id][4B seq][4B payload_len][payload...]
  static std::vector<uint8_t> encode(MsgId msg_id, uint32_t seq,
                                     const std::vector<uint8_t>& payload);

  // Attempts to decode one complete frame from the buffer.
  // Consumes bytes from buf only when returning kOk.
  static DecodeStatus tryDecode(Buffer& buf, Frame& out_frame);
};

}  // namespace snake
