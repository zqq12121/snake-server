#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace snake {

enum EventMask : uint32_t {
  kEventNone = 0,
  kEventRead = 1u << 0,
  kEventWrite = 1u << 1,
  kEventError = 1u << 2,
};

struct PollEvent {
  int fd{-1};
  uint32_t events{kEventNone};
};

// Cross-platform I/O multiplexing abstraction:
// - Linux: epoll
// - macOS: kqueue
class Poller {
 public:
  virtual ~Poller() = default;

  virtual bool add(int fd, uint32_t events) = 0;
  virtual bool update(int fd, uint32_t events) = 0;
  virtual bool remove(int fd) = 0;
  virtual int poll(int timeout_ms, std::vector<PollEvent>& active_events) = 0;
  virtual const char* backendName() const = 0;

  static std::unique_ptr<Poller> createDefault();
};

}  // namespace snake
