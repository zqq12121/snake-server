#include "net/tcp_server.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

#include "common/logger.h"

namespace snake {

namespace {

void configureSocket(int fd) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) {
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  int fd_flags = ::fcntl(fd, F_GETFD, 0);
  if (fd_flags >= 0) {
    ::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
  }

  int opt = 1;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));
#if defined(__APPLE__)
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &opt, sizeof(opt));
#endif
}

}  // namespace

TcpServer::TcpServer(const std::string& host, uint16_t port, int io_threads)
    : host_(host),
      port_(port),
      io_threads_(io_threads > 0 ? io_threads : 1),
      acceptor_loop_(std::make_unique<EventLoop>()) {}

TcpServer::~TcpServer() { stop(); }

bool TcpServer::start() {
  if (started_.exchange(true)) {
    return true;
  }

  listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listen_fd_ < 0) {
    LOG_ERROR("socket() failed, errno=" << errno);
    started_.store(false);
    return false;
  }

  int reuse = 1;
  ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  configureSocket(listen_fd_);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port_);
  if (host_.empty() || host_ == "0.0.0.0") {
    addr.sin_addr.s_addr = INADDR_ANY;
  } else if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) <= 0) {
    LOG_ERROR("Invalid bind address: " << host_);
    ::close(listen_fd_);
    listen_fd_ = -1;
    started_.store(false);
    return false;
  }

  if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    LOG_ERROR("bind(" << host_ << ":" << port_ << ") failed, errno=" << errno);
    ::close(listen_fd_);
    listen_fd_ = -1;
    started_.store(false);
    return false;
  }

  sockaddr_in bound{};
  socklen_t bound_len = sizeof(bound);
  if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
    bound_port_ = ntohs(bound.sin_port);
  } else {
    bound_port_ = port_;
  }

  if (::listen(listen_fd_, 1024) < 0) {
    LOG_ERROR("listen() failed, errno=" << errno);
    ::close(listen_fd_);
    listen_fd_ = -1;
    started_.store(false);
    return false;
  }

  worker_loops_.reserve(static_cast<size_t>(io_threads_));
  worker_threads_.reserve(static_cast<size_t>(io_threads_));
  for (int i = 0; i < io_threads_; ++i) {
    auto loop = std::make_unique<EventLoop>();
    EventLoop* raw = loop.get();
    worker_loops_.push_back(std::move(loop));
    worker_threads_.emplace_back([raw]() { raw->run(); });
  }

  acceptor_loop_->registerFd(listen_fd_, kEventRead, [this](uint32_t) { handleAccept(); });
  acceptor_thread_ = std::thread([this]() { acceptor_loop_->run(); });

  LOG_INFO("TcpServer listening on " << host_ << ":" << bound_port_ << " (backend="
                                     << pollerBackend() << ", io_threads=" << io_threads_ << ")");
  return true;
}

void TcpServer::stop() {
  if (!started_.exchange(false)) {
    return;
  }

  if (acceptor_loop_) {
    acceptor_loop_->stop();
  }
  if (acceptor_thread_.joinable()) {
    acceptor_thread_.join();
  }

  if (listen_fd_ >= 0) {
    acceptor_loop_->removeFd(listen_fd_);
    ::close(listen_fd_);
    listen_fd_ = -1;
  }

  std::vector<TcpConnectionPtr> to_close;
  {
    std::lock_guard<std::mutex> lock(conn_mu_);
    to_close.reserve(connections_.size());
    for (auto& kv : connections_) {
      to_close.push_back(kv.second);
    }
  }
  for (auto& conn : to_close) {
    conn->forceClose();
  }

  for (auto& loop : worker_loops_) {
    loop->stop();
  }
  for (auto& t : worker_threads_) {
    if (t.joinable()) {
      t.join();
    }
  }

  worker_threads_.clear();
  worker_loops_.clear();
  {
    std::lock_guard<std::mutex> lock(conn_mu_);
    connections_.clear();
  }
}

void TcpServer::handleAccept() {
  while (true) {
    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    const int client_fd =
        ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer), &peer_len);
    if (client_fd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      LOG_WARN("accept() failed, errno=" << errno);
      break;
    }

    configureSocket(client_fd);

    char ip_buf[INET_ADDRSTRLEN] = {};
    ::inet_ntop(AF_INET, &peer.sin_addr, ip_buf, sizeof(ip_buf));
    std::string peer_addr = std::string(ip_buf) + ":" + std::to_string(ntohs(peer.sin_port));

    const uint64_t conn_id = next_conn_id_.fetch_add(1, std::memory_order_relaxed);
    EventLoop* worker =
        worker_loops_[next_worker_.fetch_add(1, std::memory_order_relaxed) % worker_loops_.size()]
            .get();

    auto conn = std::make_shared<TcpConnection>(worker, conn_id, client_fd, std::move(peer_addr));
    conn->setMessageCallback(message_cb_);
    conn->setCloseCallback([this](const TcpConnectionPtr& c) { handleConnectionClosed(c); });

    {
      std::lock_guard<std::mutex> lock(conn_mu_);
      connections_[conn_id] = conn;
    }

    worker->queueInLoop([this, conn]() {
      conn->attachToLoop();
      if (conn_cb_) {
        conn_cb_(conn);
      }
    });
  }
}

void TcpServer::handleConnectionClosed(const TcpConnectionPtr& conn) {
  {
    std::lock_guard<std::mutex> lock(conn_mu_);
    connections_.erase(conn->connId());
  }
  if (close_cb_) {
    close_cb_(conn);
  }
}

}  // namespace snake
