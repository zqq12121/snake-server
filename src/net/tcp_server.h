#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "net/event_loop.h"
#include "net/tcp_connection.h"

namespace snake {

// Multi-Reactor TCP Server:
// - Acceptor runs on acceptor_loop_
// - Client sockets are dispatched round-robin to N worker EventLoop threads
class TcpServer {
 public:
  using ConnectionCallback = std::function<void(const TcpConnectionPtr&)>;
  using MessageCallback = std::function<void(const TcpConnectionPtr&, Buffer&)>;
  using CloseCallback = std::function<void(const TcpConnectionPtr&)>;

  TcpServer(const std::string& host, uint16_t port, int io_threads = 2);
  ~TcpServer();

  TcpServer(const TcpServer&) = delete;
  TcpServer& operator=(const TcpServer&) = delete;

  void setConnectionCallback(ConnectionCallback cb) { conn_cb_ = std::move(cb); }
  void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }
  void setCloseCallback(CloseCallback cb) { close_cb_ = std::move(cb); }

  bool start();
  void stop();

  uint16_t boundPort() const { return bound_port_; }
  const char* pollerBackend() const { return acceptor_loop_->pollerBackend(); }

 private:
  void handleAccept();
  void handleConnectionClosed(const TcpConnectionPtr& conn);

  std::string host_;
  uint16_t port_;
  uint16_t bound_port_{0};
  int io_threads_;

  int listen_fd_{-1};
  std::atomic<bool> started_{false};
  std::atomic<uint64_t> next_conn_id_{1};
  std::atomic<size_t> next_worker_{0};

  std::unique_ptr<EventLoop> acceptor_loop_;
  std::thread acceptor_thread_;

  std::vector<std::unique_ptr<EventLoop>> worker_loops_;
  std::vector<std::thread> worker_threads_;

  std::mutex conn_mu_;
  std::unordered_map<uint64_t, TcpConnectionPtr> connections_;

  ConnectionCallback conn_cb_;
  MessageCallback message_cb_;
  CloseCallback close_cb_;
};

}  // namespace snake
