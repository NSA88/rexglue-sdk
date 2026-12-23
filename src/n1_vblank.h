// Private Fable II helpers. No symbols or live state shared across DLLs.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace rex::n1_vblank {

inline bool Enabled(const char* name) {
#if defined(_MSC_VER)
  char value[32] = {};
  size_t size = 0;
  if (::getenv_s(&size, value, sizeof(value), name) != 0) {
    return true;  // A nonempty long value also disables an opted-out feature.
  }
#else
  const char* value = std::getenv(name);
  if (!value) {
    return false;
  }
#endif
  return value[0] && !(value[0] == '0' && !value[1]);
}

using Clock = std::chrono::steady_clock;

inline double Milliseconds(Clock::duration elapsed) {
  return std::chrono::duration<double, std::milli>(elapsed).count();
}

constexpr uint32_t kGroupSize = 4;
struct Batch {
  uint64_t signals = 0;
  uint64_t yields = 0;
};

// Drain exactly the deadlines due at the sampled guest time. Never advance
// the clock for a yield or include ticks elapsed during a callback in this
// batch. Keep the group budget until the worker actually requests a sleep.
template <typename Emit, typename Yield>
Batch Drain(uint64_t now, uint64_t& last, uint64_t interval, bool paced,
            uint32_t& consecutive, Emit emit, Yield yield_cpu,
            const std::atomic<bool>* running = nullptr) {
  Batch batch;
  if (!paced) {
    consecutive = 0;
  }
  while (now - last >= interval) {
    if (paced && consecutive == kGroupSize) {
      yield_cpu();
      ++batch.yields;
      consecutive = 0;
    }
    // During shutdown abandon outstanding guest deadlines before teardown.
    if (running && !running->load(std::memory_order_relaxed)) break;
    emit();
    last += interval;
    ++batch.signals;
    if (paced) {
      ++consecutive;
    }
  }
  return batch;
}

}  // namespace rex::n1_vblank
