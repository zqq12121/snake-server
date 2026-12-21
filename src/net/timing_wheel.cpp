#include "net/timing_wheel.h"

#include <algorithm>
#include <utility>

namespace snake {

TimingWheel::TimingWheel(size_t num_slots)
    : num_slots_(std::max<size_t>(1, num_slots)), slots_(num_slots_) {}

TimingWheel::TimerId TimingWheel::schedule(size_t delay_ticks, Callback cb) {
  if (delay_ticks == 0) {
    delay_ticks = 1;
  }
  const TimerId id = next_id_++;
  const size_t rounds = (delay_ticks - 1) / num_slots_;
  const size_t target_slot = (current_slot_ + delay_ticks) % num_slots_;

  auto& bucket = slots_[target_slot];
  bucket.push_back(Entry{id, rounds, std::move(cb)});
  auto it = std::prev(bucket.end());
  locators_[id] = Locator{target_slot, it};
  return id;
}

bool TimingWheel::cancel(TimerId id) {
  auto it = locators_.find(id);
  if (it == locators_.end()) {
    return false;
  }
  slots_[it->second.slot].erase(it->second.it);
  locators_.erase(it);
  return true;
}

void TimingWheel::tick() {
  current_slot_ = (current_slot_ + 1) % num_slots_;
  auto& bucket = slots_[current_slot_];

  std::vector<Callback> ready;
  for (auto it = bucket.begin(); it != bucket.end();) {
    if (it->rounds > 0) {
      --it->rounds;
      ++it;
    } else {
      ready.push_back(std::move(it->cb));
      locators_.erase(it->id);
      it = bucket.erase(it);
    }
  }

  for (auto& cb : ready) {
    if (cb) {
      cb();
    }
  }
}

}  // namespace snake
