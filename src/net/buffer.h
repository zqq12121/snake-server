#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace snake {

// Auto-growing byte buffer inspired by muduo::net::Buffer.
// Layout: [0 .. read_idx_)(readable: read_idx_ .. write_idx_)(writable: write_idx_ .. size)
class Buffer {
 public:
  static constexpr size_t kInitialSize = 4096;

  explicit Buffer(size_t initial_size = kInitialSize);

  size_t readableBytes() const { return write_idx_ - read_idx_; }
  size_t writableBytes() const { return buf_.size() - write_idx_; }
  size_t prependableBytes() const { return read_idx_; }

  const char* peek() const { return buf_.data() + read_idx_; }

  void retrieve(size_t len);
  void retrieveAll();

  void append(const void* data, size_t len);
  void append(const std::vector<uint8_t>& data);
  void append(const std::string& data);

  // Uses scatter-gather readv() with a stack buffer to drain bursts efficiently.
  ssize_t readFd(int fd, int& saved_errno);

 private:
  void ensureWritableBytes(size_t len);

  std::vector<char> buf_;
  size_t read_idx_{0};
  size_t write_idx_{0};
};

}  // namespace snake
