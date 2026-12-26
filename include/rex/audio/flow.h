#pragma once

#include <atomic>
#include <cstdint>

namespace rex::audio::flow {

// Optional aggregate counters only. No PCM, guest pointers or voice IDs
// are retained. The producer's existing reporting window drains the totals.
inline std::atomic<bool> enabled{false};
inline std::atomic<uint32_t> packets{0}, split{0}, frames{0}, blocks{0}, failures{0}, submitted{0};
inline void Count(std::atomic<uint32_t>& counter, uint32_t n = 1) {
  if (enabled.load(std::memory_order_relaxed))
    counter.fetch_add(n, std::memory_order_relaxed);
}
inline uint32_t Take(std::atomic<uint32_t>& counter) {
  return counter.exchange(0, std::memory_order_relaxed);
}

}  // namespace rex::audio::flow
