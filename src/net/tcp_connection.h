#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "net/buffer.h"

namespace snake {

class EventLoop;
class TcpConnection;
using TcpConnectionPtr = std::shared_ptr<TcpConnection>;

class TcpConnection : public std::enable_shared_from_this<TcpConnection> {
 public:
  using MessageCallback = std::function<void(const TcpConnectionPtr&, Buffer&)>;
  using CloseCallback = std::function<void(const TcpConnectionPtr&)>;

  TcpConnection(EventLoop* loop, uint64_t conn_id, int fd, std::string peer_addr);
  ~TcpConnection();

  TcpConnection(const TcpConnection&) = delete;
  TcpConnection& operator=(const TcpConnection&) = delete;

  uint64_t connId() const { return conn_id_; }
  int fd() const { return fd_; }
  const std::string& peerAddr() const { return peer_addr_; }
  bool isConnected() const { return connected_.load(std::memory_order_acquire); }
  EventLoop* loop() const { return loop_; }

  void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }
  void setCloseCallback(CloseCallback cb) { close_cb_ = std::move(cb); }

  // Must be called on the owning EventLoop thread.
  void attachToLoop();

  // Thread-safe send: may be called from any thread (e.g., Game Logic Thread).
  void send(std::vector<uint8_t> data);

  // Thread-safe force close.
  void forceClose();

 private:
  void handleEvent(uint32_t events);
  void handleRead();
  void handleWrite();
  void handleClose();
  void sendInLoop(const uint8_t* data, size_t len);

  EventLoop* loop_;
  uint64_t conn_id_;
  int fd_;
  std::string peer_addr_;
  std::atomic<bool> connected_{false};
  bool write_enabled_{false};

  Buffer input_buf_;
  Buffer output_buf_;

  MessageCallback message_cb_;
  CloseCallback close_cb_;
};

}  // namespace snake
