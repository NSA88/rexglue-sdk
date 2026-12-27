#pragma once

#include <condition_variable>
#include <mutex>

namespace rex::ui::paint_detail {

// The UI thread checks the flag under this mutex and may already be asleep.
// Coalescing an OS paint request must not suppress a new guest wake.
inline void RequestTick(std::mutex& mutex, std::condition_variable& signal, bool& requested) {
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (requested)
      return;
    requested = true;
  }
  signal.notify_one();
}
}  // namespace rex::ui::paint_detail
