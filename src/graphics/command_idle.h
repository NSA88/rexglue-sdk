#pragma once

#include <cstdint>

namespace rex::graphics::command_idle {

// Owned by the command processor thread. The backend sets 'pending' only
// when the guest may be waiting on a query in a closed submission.
struct CompletionPoll {
  bool pending = false;
  uint32_t attempts = 0;

  // Only a backend which checked all its progress sources may opt in.
  // Never back off on an alert, a notification, or a pending query.
  bool can_back_off = false;
  uint32_t empty_timeouts = 0;

  void WaitFinished(bool timeout) {
    if (timeout && can_back_off && !pending) {
      if (empty_timeouts < 3) ++empty_timeouts;
    } else {
      empty_timeouts = 0;
    }
  }

  uint32_t NextMillis(bool event_driven = false) {
    if (!pending) {
      return event_driven && can_back_off ? (5u << empty_timeouts) : 5u;
    }
    // Do not poll faster indefinitely on a saturated GPU.
    constexpr uint32_t kDelays[] = {1, 1, 2, 5};
    return kDelays[attempts < 3 ? attempts++ : 3];
  }
};

inline thread_local CompletionPoll poll;

}  // namespace rex::graphics::command_idle
