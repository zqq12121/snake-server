#include "net/buffer.h"

#include <sys/uio.h>
#include <algorithm>
#include <cerrno>
#include <cstring>

namespace snake {

Buffer::Buffer(size_t initial_size) : buf_(initial_size) {}

void Buffer::retrieve(size_t len) {
  if (len < readableBytes()) {
    read_idx_ += len;
  } else {
    retrieveAll();
  }
}

void Buffer::retrieveAll() {
  read_idx_ = 0;
  write_idx_ = 0;
}

void Buffer::append(const void* data, size_t len) {
  if (len == 0) return;
  ensureWritableBytes(len);
  std::memcpy(buf_.data() + write_idx_, data, len);
  write_idx_ += len;
}

void Buffer::append(const std::vector<uint8_t>& data) { append(data.data(), data.size()); }

void Buffer::append(const std::string& data) { append(data.data(), data.size()); }

void Buffer::ensureWritableBytes(size_t len) {
  if (writableBytes() >= len) {
    return;
  }
  if (writableBytes() + prependableBytes() >= len) {
    const size_t readable = readableBytes();
    std::memmove(buf_.data(), buf_.data() + read_idx_, readable);
    read_idx_ = 0;
    write_idx_ = readable;
  } else {
    buf_.resize(write_idx_ + len);
  }
}

ssize_t Buffer::readFd(int fd, int& saved_errno) {
  char extra_buf[65536];
  struct iovec vec[2];
  const size_t writable = writableBytes();

  vec[0].iov_base = buf_.data() + write_idx_;
  vec[0].iov_len = writable;
  vec[1].iov_base = extra_buf;
  vec[1].iov_len = sizeof(extra_buf);

  const int iovcnt = (writable < sizeof(extra_buf)) ? 2 : 1;
  const ssize_t n = ::readv(fd, vec, iovcnt);
  if (n < 0) {
    saved_errno = errno;
  } else if (static_cast<size_t>(n) <= writable) {
    write_idx_ += static_cast<size_t>(n);
  } else {
    write_idx_ = buf_.size();
    append(extra_buf, static_cast<size_t>(n) - writable);
  }
  return n;
}

}  // namespace snake
