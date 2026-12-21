#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "net/poller.h"

namespace snake {

// Single-threaded Reactor event loop owning a Poller and a cross-platform wakeup pipe.
class EventLoop {
 public:
  using FdCallback = std::function<void(uint32_t events)>;
  using Functor = std::function<void()>;

  EventLoop();
  ~EventLoop();

  EventLoop(const EventLoop&) = delete;
  EventLoop& operator=(const EventLoop&) = delete;

  void run();
  void stop();

  bool isInLoopThread() const { return owner_thread_id_ == std::this_thread::get_id(); }

  void runInLoop(Functor cb);
  void queueInLoop(Functor cb);

  bool registerFd(int fd, uint32_t events, FdCallback cb);
  bool updateFd(int fd, uint32_t events);
  void removeFd(int fd);

  const char* pollerBackend() const { return poller_->backendName(); }

 private:
  void wakeup();
  void handleWakeupRead();
  void runPendingFunctors();

  std::unique_ptr<Poller> poller_;
  int wakeup_fds_[2]{-1, -1};
  std::atomic<bool> running_{false};
  std::thread::id owner_thread_id_{};

  std::unordered_map<int, FdCallback> handlers_;
  std::mutex pending_mu_;
  std::vector<Functor> pending_functors_;
};

}  // namespace snake
