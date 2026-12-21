#pragma once

#include <mutex>
#include <utility>
#include <vector>

namespace snake {

// Batch-drainable thread-safe MPSC queue used to decouple IO threads from the
// single-threaded game logic tick loop.
template <typename T>
class MpscQueue {
 public:
  void push(T item) {
    std::lock_guard<std::mutex> lock(mu_);
    queue_.push_back(std::move(item));
  }

  void drainTo(std::vector<T>& out) {
    out.clear();
    std::lock_guard<std::mutex> lock(mu_);
    out.swap(queue_);
  }

  bool empty() const {
    std::lock_guard<std::mutex> lock(mu_);
    return queue_.empty();
  }

 private:
  mutable std::mutex mu_;
  std::vector<T> queue_;
};

}  // namespace snake
