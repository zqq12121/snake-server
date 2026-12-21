#include "net/tcp_connection.h"

#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <utility>

#include "common/logger.h"
#include "net/event_loop.h"
#include "net/poller.h"

namespace snake {

namespace {

ssize_t sendNonBlock(int fd, const void* data, size_t len) {
#if defined(__linux__)
  return ::send(fd, data, len, MSG_NOSIGNAL);
#else
  return ::send(fd, data, len, 0);
#endif
}

}  // namespace

TcpConnection::TcpConnection(EventLoop* loop, uint64_t conn_id, int fd, std::string peer_addr)
    : loop_(loop), conn_id_(conn_id), fd_(fd), peer_addr_(std::move(peer_addr)) {}

TcpConnection::~TcpConnection() {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

void TcpConnection::attachToLoop() {
  connected_.store(true, std::memory_order_release);
  std::weak_ptr<TcpConnection> weak = weak_from_this();
  loop_->registerFd(fd_, kEventRead, [weak](uint32_t events) {
    if (auto self = weak.lock()) {
      self->handleEvent(events);
    }
  });
}

void TcpConnection::send(std::vector<uint8_t> data) {
  if (!connected_.load(std::memory_order_acquire) || data.empty()) {
    return;
  }
  if (loop_->isInLoopThread()) {
    sendInLoop(data.data(), data.size());
  } else {
    auto self = shared_from_this();
    loop_->queueInLoop([self = std::move(self), buf = std::move(data)]() {
      self->sendInLoop(buf.data(), buf.size());
    });
  }
}

void TcpConnection::forceClose() {
  if (!connected_.load(std::memory_order_acquire)) {
    return;
  }
  auto self = shared_from_this();
  loop_->runInLoop([self = std::move(self)]() { self->handleClose(); });
}

void TcpConnection::sendInLoop(const uint8_t* data, size_t len) {
  if (!connected_.load(std::memory_order_acquire) || fd_ < 0) {
    return;
  }

  size_t remaining = len;
  ssize_t written = 0;

  if (!write_enabled_ && output_buf_.readableBytes() == 0) {
    written = sendNonBlock(fd_, data, len);
    if (written >= 0) {
      remaining = len - static_cast<size_t>(written);
    } else {
      written = 0;
      if (errno != EAGAIN && errno != EWOULDBLOCK) {
        if (errno == EPIPE || errno == ECONNRESET) {
          handleClose();
          return;
        }
      }
    }
  }

  if (remaining > 0) {
    output_buf_.append(data + written, remaining);
    if (!write_enabled_) {
      write_enabled_ = true;
      loop_->updateFd(fd_, kEventRead | kEventWrite);
    }
  }
}

void TcpConnection::handleEvent(uint32_t events) {
  auto guard = shared_from_this();
  if (events & kEventError) {
    handleClose();
    return;
  }
  if (events & kEventRead) {
    handleRead();
  }
  if (connected_.load(std::memory_order_acquire) && (events & kEventWrite)) {
    handleWrite();
  }
}

void TcpConnection::handleRead() {
  if (!connected_.load(std::memory_order_acquire)) {
    return;
  }
  int saved_errno = 0;
  const ssize_t n = input_buf_.readFd(fd_, saved_errno);
  if (n > 0) {
    if (message_cb_) {
      message_cb_(shared_from_this(), input_buf_);
    }
  } else if (n == 0) {
    handleClose();
  } else {
    if (saved_errno != EAGAIN && saved_errno != EWOULDBLOCK && saved_errno != EINTR) {
      LOG_DEBUG("Read error on conn " << conn_id_ << ", errno=" << saved_errno);
      handleClose();
    }
  }
}

void TcpConnection::handleWrite() {
  if (!connected_.load(std::memory_order_acquire) || output_buf_.readableBytes() == 0) {
    return;
  }
  const ssize_t n = sendNonBlock(fd_, output_buf_.peek(), output_buf_.readableBytes());
  if (n > 0) {
    output_buf_.retrieve(static_cast<size_t>(n));
    if (output_buf_.readableBytes() == 0 && write_enabled_) {
      write_enabled_ = false;
      loop_->updateFd(fd_, kEventRead);
    }
  } else if (n < 0) {
    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
      handleClose();
    }
  }
}

void TcpConnection::handleClose() {
  bool expected = true;
  if (!connected_.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
    return;
  }
  auto guard = shared_from_this();
  if (fd_ >= 0) {
    loop_->removeFd(fd_);
    ::close(fd_);
    fd_ = -1;
  }
  if (close_cb_) {
    close_cb_(guard);
  }
}

}  // namespace snake
