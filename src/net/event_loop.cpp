#include "net/event_loop.h"

#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <utility>

#include "common/logger.h"

namespace snake {

namespace {

void setNonBlocking(int fd) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) {
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  int fd_flags = ::fcntl(fd, F_GETFD, 0);
  if (fd_flags >= 0) {
    ::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
  }
}

}  // namespace

EventLoop::EventLoop() : poller_(Poller::createDefault()) {
  if (::pipe(wakeup_fds_) == 0) {
    setNonBlocking(wakeup_fds_[0]);
    setNonBlocking(wakeup_fds_[1]);
    registerFd(wakeup_fds_[0], kEventRead, [this](uint32_t) { handleWakeupRead(); });
  } else {
    LOG_ERROR("pipe() failed in EventLoop, errno=" << errno);
  }
}

EventLoop::~EventLoop() {
  if (wakeup_fds_[0] >= 0) {
    poller_->remove(wakeup_fds_[0]);
    ::close(wakeup_fds_[0]);
  }
  if (wakeup_fds_[1] >= 0) {
    ::close(wakeup_fds_[1]);
  }
}

void EventLoop::run() {
  owner_thread_id_ = std::this_thread::get_id();
  running_.store(true, std::memory_order_release);

  std::vector<PollEvent> active_events;
  active_events.reserve(128);

  while (running_.load(std::memory_order_acquire)) {
    const int n = poller_->poll(50, active_events);
    if (n < 0) {
      LOG_ERROR("Poller::poll failed, errno=" << errno);
      break;
    }

    for (const auto& ev : active_events) {
      FdCallback cb;
      auto it = handlers_.find(ev.fd);
      if (it != handlers_.end()) {
        cb = it->second;
      }
      if (cb) {
        cb(ev.events);
      }
    }

    runPendingFunctors();
  }

  // Drain any remaining functors before exit.
  runPendingFunctors();
}

void EventLoop::stop() {
  running_.store(false, std::memory_order_release);
  wakeup();
}

void EventLoop::runInLoop(Functor cb) {
  if (running_.load(std::memory_order_acquire) && isInLoopThread()) {
    cb();
  } else {
    queueInLoop(std::move(cb));
  }
}

void EventLoop::queueInLoop(Functor cb) {
  {
    std::lock_guard<std::mutex> lock(pending_mu_);
    pending_functors_.push_back(std::move(cb));
  }
  wakeup();
}

bool EventLoop::registerFd(int fd, uint32_t events, FdCallback cb) {
  if (!poller_->add(fd, events)) {
    return false;
  }
  handlers_[fd] = std::move(cb);
  return true;
}

bool EventLoop::updateFd(int fd, uint32_t events) { return poller_->update(fd, events); }

void EventLoop::removeFd(int fd) {
  poller_->remove(fd);
  handlers_.erase(fd);
}

void EventLoop::wakeup() {
  if (wakeup_fds_[1] >= 0) {
    const uint8_t byte = 1;
    ssize_t n = ::write(wakeup_fds_[1], &byte, sizeof(byte));
    (void)n;
  }
}

void EventLoop::handleWakeupRead() {
  char buf[64];
  while (::read(wakeup_fds_[0], buf, sizeof(buf)) > 0) {
  }
}

void EventLoop::runPendingFunctors() {
  std::vector<Functor> functors;
  {
    std::lock_guard<std::mutex> lock(pending_mu_);
    functors.swap(pending_functors_);
  }
  for (auto& fn : functors) {
    if (fn) {
      fn();
    }
  }
}

}  // namespace snake
