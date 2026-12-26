#pragma once

#include <cstddef>
#include <cstdint>

namespace rex::graphics::vulkan {

// Read only issued, consecutive slots covered by a completed submission.
// A gap may contain a reset slot that will never become available. Don't
// cross submissions even if their pool indices happen to be consecutive.
template <typename Queue, typename Read, typename Deliver>
void DrainCompletedQueries(Queue& pending, uint64_t completed, Read read, Deliver deliver) {
  constexpr uint32_t kMaxBatch = 64;
  uint64_t values[kMaxBatch];
  while (!pending.empty() && pending.front().submission <= completed) {
    const uint64_t submission = pending.front().submission;
    const uint32_t first = pending.front().host_index;
    uint32_t count = 1;
    while (count < kMaxBatch && count < pending.size() &&
           pending[count].submission == submission &&
           pending[count].host_index == uint64_t(first) + count) {
      ++count;
    }
    const bool success = read(first, count, values);
    for (uint32_t i = 0; i < count; ++i) {
      // Partial output on an unsuccessful bulk read is undefined. Retain
      // the original per-slot fallback for just the failed queries.
      uint64_t sample = 0;
      bool available = success;
      if (success) {
        sample = values[i];
      } else if (count > 1) {
        available = read(first + i, 1, &sample);
      }
      deliver(pending.front().end_address, available, sample);
      pending.pop_front();
    }
  }
}

}  // namespace rex::graphics::vulkan
