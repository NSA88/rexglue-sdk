#pragma once

#include <cstdint>

namespace rex::graphics::command_idle {

// Owned by the command processor thread. The backend sets 'pending' only
// when the guest may be waiting on a query in a closed submission.
struct CompletionPoll {
  bool pending = false;
  uint32_t attempts = 0;

  uint32_t NextMillis() {
    if (!pending)
      return 5;
    // Do not poll faster indefinitely on a saturated GPU.
    constexpr uint32_t kDelays[] = {1, 1, 2, 5};
    return kDelays[attempts < 3 ? attempts++ : 3];
  }
};

inline thread_local CompletionPoll poll;

}  // namespace rex::graphics::command_idle
