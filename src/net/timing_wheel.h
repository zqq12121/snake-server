#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>
#include <vector>

namespace snake {

// O(1) schedule / cancel hashed timing wheel with rotation rounds for arbitrary delays.
class TimingWheel {
 public:
  using TimerId = uint64_t;
  using Callback = std::function<void()>;

  explicit TimingWheel(size_t num_slots = 64);

  // Schedules callback to fire after delay_ticks ticks (min 1).
  TimerId schedule(size_t delay_ticks, Callback cb);

  // Cancels a pending timer in O(1). Returns true if found and removed.
  bool cancel(TimerId id);

  // Advances the wheel by one tick and executes all expired callbacks.
  void tick();

  size_t activeCount() const { return locators_.size(); }

 private:
  struct Entry {
    TimerId id;
    size_t rounds;
    Callback cb;
  };

  struct Locator {
    size_t slot;
    std::list<Entry>::iterator it;
  };

  size_t num_slots_;
  size_t current_slot_{0};
  TimerId next_id_{1};
  std::vector<std::list<Entry>> slots_;
  std::unordered_map<TimerId, Locator> locators_;
};

}  // namespace snake
