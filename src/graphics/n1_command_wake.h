// Single-consumer wait protocol for the Windows GPU ring. No OS dependency.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace rex::graphics::n1_queue {
using Slot = std::atomic<uint32_t>;
constexpr uint32_t kActive = 0, kArmed = 1, kClaimed = 2;

inline uint32_t Micros() {
  using namespace std::chrono;
  return static_cast<uint32_t>(
      duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

// Must follow the seq_cst pointer store. Either the producer observes an armed
// consumer or the consumer's post-arm load observes the publication. Control
// tasks and shutdown always signal their own event, independent of this slot.
inline bool ClaimWake(Slot& slot, bool measure) {
  if (slot.load() != kArmed) return false;
  uint32_t expected = kArmed;
  const uint32_t stamp = measure ? Micros() : kClaimed;
  return slot.compare_exchange_strong(expected, stamp > kClaimed ? stamp : kClaimed);
}

struct Result {
  uint32_t before_us = 0;
  uint32_t after_us = 0;
  bool timed = false;
  bool waited = false;
};

template <class StillEmpty, class Sleep>
inline Result WaitIfEmpty(Slot& slot, bool measure, StillEmpty empty, Sleep sleep) {
  Result result;
  const uint32_t start = measure ? Micros() : 0;
  slot.store(kArmed);
  if (empty()) {
    result.waited = true;
    sleep();
  }
  const uint32_t stamp = slot.exchange(kActive);
  if (measure && stamp > kClaimed) {
    // Wrap is intentional. A bounded idle poll is much shorter than 2^32 microseconds.
    const uint32_t total = Micros() - start;
    const uint32_t before = stamp - start;
    if (before <= total) {
      result.before_us = before;
      result.after_us = total - before;
      result.timed = true;
    }
  }
  return result;
}

// Adapt to observed short gaps without extending the existing 64-pause ceiling.
// Step down on a real wait. Step up when polling repeatedly found work.
class PollBudget {
 public:
  uint32_t limit() const { return limit_; }
  void finish(bool blocked) {
    if (blocked) {
      if (limit_ > 8) limit_ = limit_ < 16 ? 8 : limit_ >> 1;
    } else if (limit_ < 64) {
      limit_ += 8;
      if (limit_ > 64) limit_ = 64;
    }
  }
 private:
  uint32_t limit_ = 64;
};
}  // namespace rex::graphics::n1_queue
