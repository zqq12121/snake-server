#include "protocol/codec.h"

#include <cstring>

#include "net/buffer.h"

namespace snake {

namespace {

uint16_t readBe16(const uint8_t* p) {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t readBe32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

}  // namespace

void ByteWriter::writeU8(uint8_t v) { data_.push_back(v); }

void ByteWriter::writeU16(uint16_t v) {
  data_.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  data_.push_back(static_cast<uint8_t>(v & 0xFF));
}

void ByteWriter::writeU32(uint32_t v) {
  data_.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
  data_.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  data_.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  data_.push_back(static_cast<uint8_t>(v & 0xFF));
}

void ByteWriter::writeU64(uint64_t v) {
  writeU32(static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
  writeU32(static_cast<uint32_t>(v & 0xFFFFFFFFu));
}

void ByteWriter::writeString(const std::string& s) {
  const uint16_t len = static_cast<uint16_t>(s.size() > 65535 ? 65535 : s.size());
  writeU16(len);
  data_.insert(data_.end(), s.begin(), s.begin() + len);
}

bool ByteReader::readU8(uint8_t& out) {
  if (remaining() < 1) return false;
  out = data_[pos_++];
  return true;
}

bool ByteReader::readU16(uint16_t& out) {
  if (remaining() < 2) return false;
  out = readBe16(data_ + pos_);
  pos_ += 2;
  return true;
}

bool ByteReader::readU32(uint32_t& out) {
  if (remaining() < 4) return false;
  out = readBe32(data_ + pos_);
  pos_ += 4;
  return true;
}

bool ByteReader::readU64(uint64_t& out) {
  uint32_t hi = 0;
  uint32_t lo = 0;
  if (!readU32(hi) || !readU32(lo)) return false;
  out = (static_cast<uint64_t>(hi) << 32) | lo;
  return true;
}

bool ByteReader::readString(std::string& out, size_t max_len) {
  uint16_t len = 0;
  if (!readU16(len)) return false;
  if (len > max_len || remaining() < len) return false;
  out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
  pos_ += len;
  return true;
}

std::vector<uint8_t> Codec::encode(MsgId msg_id, uint32_t seq,
                                   const std::vector<uint8_t>& payload) {
  ByteWriter w(kFrameHeaderSize + payload.size());
  w.writeU16(kProtocolMagic);
  w.writeU16(static_cast<uint16_t>(msg_id));
  w.writeU32(seq);
  w.writeU32(static_cast<uint32_t>(payload.size()));
  auto& out = w.mutableData();
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

DecodeStatus Codec::tryDecode(Buffer& buf, Frame& out_frame) {
  if (buf.readableBytes() < kFrameHeaderSize) {
    return DecodeStatus::kIncomplete;
  }

  const auto* hdr = reinterpret_cast<const uint8_t*>(buf.peek());
  const uint16_t magic = readBe16(hdr);
  if (magic != kProtocolMagic) {
    return DecodeStatus::kInvalid;
  }

  const uint16_t msg_id = readBe16(hdr + 2);
  const uint32_t seq = readBe32(hdr + 4);
  const uint32_t payload_len = readBe32(hdr + 8);

  if (payload_len > kMaxPayloadSize) {
    return DecodeStatus::kInvalid;
  }

  const size_t total_len = kFrameHeaderSize + static_cast<size_t>(payload_len);
  if (buf.readableBytes() < total_len) {
    return DecodeStatus::kIncomplete;
  }

  out_frame.msg_id = static_cast<MsgId>(msg_id);
  out_frame.seq = seq;
  out_frame.payload.resize(payload_len);
  if (payload_len > 0) {
    std::memcpy(out_frame.payload.data(), hdr + kFrameHeaderSize, payload_len);
  }

  buf.retrieve(total_len);
  return DecodeStatus::kOk;
}

}  // namespace snake
