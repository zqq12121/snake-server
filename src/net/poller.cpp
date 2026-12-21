#include "net/poller.h"

#include <unistd.h>
#include <cerrno>
#include <unordered_map>

#include "common/logger.h"

#if defined(__linux__)
#include <sys/epoll.h>
#elif defined(__APPLE__)
#include <sys/event.h>
#include <sys/time.h>
#include <sys/types.h>
#else
#include <poll.h>
#endif

namespace snake {

#if defined(__linux__)

class EpollPoller final : public Poller {
 public:
  EpollPoller() : epoll_fd_(::epoll_create1(EPOLL_CLOEXEC)), events_(128) {
    if (epoll_fd_ < 0) {
      LOG_ERROR("epoll_create1 failed, errno=" << errno);
    }
  }

  ~EpollPoller() override {
    if (epoll_fd_ >= 0) {
      ::close(epoll_fd_);
    }
  }

  bool add(int fd, uint32_t events) override {
    epoll_event ev{};
    ev.data.fd = fd;
    ev.events = toEpollMask(events);
    return ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) == 0;
  }

  bool update(int fd, uint32_t events) override {
    epoll_event ev{};
    ev.data.fd = fd;
    ev.events = toEpollMask(events);
    return ::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev) == 0;
  }

  bool remove(int fd) override {
    return ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr) == 0;
  }

  int poll(int timeout_ms, std::vector<PollEvent>& active_events) override {
    active_events.clear();
    const int n = ::epoll_wait(epoll_fd_, events_.data(), static_cast<int>(events_.size()),
                               timeout_ms);
    if (n < 0) {
      if (errno == EINTR) return 0;
      return -1;
    }
    for (int i = 0; i < n; ++i) {
      uint32_t mask = kEventNone;
      if (events_[i].events & (EPOLLIN | EPOLLPRI | EPOLLRDHUP | EPOLLHUP)) {
        mask |= kEventRead;
      }
      if (events_[i].events & EPOLLOUT) {
        mask |= kEventWrite;
      }
      if (events_[i].events & EPOLLERR) {
        mask |= kEventError;
      }
      active_events.push_back(PollEvent{events_[i].data.fd, mask});
    }
    if (static_cast<size_t>(n) == events_.size()) {
      events_.resize(events_.size() * 2);
    }
    return n;
  }

  const char* backendName() const override { return "epoll"; }

 private:
  static uint32_t toEpollMask(uint32_t events) {
    uint32_t m = EPOLLRDHUP;
    if (events & kEventRead) m |= EPOLLIN | EPOLLPRI;
    if (events & kEventWrite) m |= EPOLLOUT;
    return m;
  }

  int epoll_fd_{-1};
  std::vector<epoll_event> events_;
};

#elif defined(__APPLE__)

class KqueuePoller final : public Poller {
 public:
  KqueuePoller() : kq_fd_(::kqueue()), events_(128) {
    if (kq_fd_ < 0) {
      LOG_ERROR("kqueue() failed, errno=" << errno);
    }
  }

  ~KqueuePoller() override {
    if (kq_fd_ >= 0) {
      ::close(kq_fd_);
    }
  }

  bool add(int fd, uint32_t events) override {
    struct kevent changes[2];
    int count = 0;
    if (events & kEventRead) {
      EV_SET(&changes[count++], fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, nullptr);
    }
    if (events & kEventWrite) {
      EV_SET(&changes[count++], fd, EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0, nullptr);
    }
    if (count > 0 && ::kevent(kq_fd_, changes, count, nullptr, 0, nullptr) < 0) {
      return false;
    }
    masks_[fd] = events;
    return true;
  }

  bool update(int fd, uint32_t events) override {
    const uint32_t old_mask = masks_.count(fd) ? masks_[fd] : kEventNone;
    struct kevent changes[2];
    int count = 0;

    const bool old_r = (old_mask & kEventRead) != 0;
    const bool new_r = (events & kEventRead) != 0;
    if (old_r != new_r) {
      EV_SET(&changes[count++], fd, EVFILT_READ, new_r ? (EV_ADD | EV_ENABLE) : EV_DELETE, 0, 0,
             nullptr);
    }

    const bool old_w = (old_mask & kEventWrite) != 0;
    const bool new_w = (events & kEventWrite) != 0;
    if (old_w != new_w) {
      EV_SET(&changes[count++], fd, EVFILT_WRITE, new_w ? (EV_ADD | EV_ENABLE) : EV_DELETE, 0, 0,
             nullptr);
    }

    if (count > 0 && ::kevent(kq_fd_, changes, count, nullptr, 0, nullptr) < 0) {
      return false;
    }
    masks_[fd] = events;
    return true;
  }

  bool remove(int fd) override {
    auto it = masks_.find(fd);
    if (it == masks_.end()) return true;

    const uint32_t old_mask = it->second;
    masks_.erase(it);

    struct kevent changes[2];
    int count = 0;
    if (old_mask & kEventRead) {
      EV_SET(&changes[count++], fd, EVFILT_READ, EV_DELETE, 0, 0, nullptr);
    }
    if (old_mask & kEventWrite) {
      EV_SET(&changes[count++], fd, EVFILT_WRITE, EV_DELETE, 0, 0, nullptr);
    }
    if (count > 0) {
      ::kevent(kq_fd_, changes, count, nullptr, 0, nullptr);
    }
    return true;
  }

  int poll(int timeout_ms, std::vector<PollEvent>& active_events) override {
    active_events.clear();
    struct timespec ts{};
    struct timespec* ts_ptr = nullptr;
    if (timeout_ms >= 0) {
      ts.tv_sec = timeout_ms / 1000;
      ts.tv_nsec = (timeout_ms % 1000) * 1000000L;
      ts_ptr = &ts;
    }

    const int n =
        ::kevent(kq_fd_, nullptr, 0, events_.data(), static_cast<int>(events_.size()), ts_ptr);
    if (n < 0) {
      if (errno == EINTR) return 0;
      return -1;
    }

    std::unordered_map<int, uint32_t> merged;
    merged.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
      const int fd = static_cast<int>(events_[i].ident);
      uint32_t mask = kEventNone;
      if (events_[i].filter == EVFILT_READ) {
        mask |= kEventRead;
      } else if (events_[i].filter == EVFILT_WRITE) {
        mask |= kEventWrite;
      }
      if (events_[i].flags & EV_EOF) {
        mask |= kEventRead;
      }
      if (events_[i].flags & EV_ERROR) {
        mask |= kEventError;
      }
      merged[fd] |= mask;
    }

    active_events.reserve(merged.size());
    for (const auto& kv : merged) {
      active_events.push_back(PollEvent{kv.first, kv.second});
    }

    if (static_cast<size_t>(n) == events_.size()) {
      events_.resize(events_.size() * 2);
    }
    return static_cast<int>(active_events.size());
  }

  const char* backendName() const override { return "kqueue"; }

 private:
  int kq_fd_{-1};
  std::vector<struct kevent> events_;
  std::unordered_map<int, uint32_t> masks_;
};

#endif

std::unique_ptr<Poller> Poller::createDefault() {
#if defined(__linux__)
  return std::make_unique<EpollPoller>();
#elif defined(__APPLE__)
  return std::make_unique<KqueuePoller>();
#else
#error "Unsupported platform: requires Linux (epoll) or macOS (kqueue)"
#endif
}

}  // namespace snake
