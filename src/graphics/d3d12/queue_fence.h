#pragma once

#include <cstdint>

namespace rex::graphics::d3d12 {

// HRESULT is signed. S_OK (0) must proceed to registration, and either
// failure must return before we wait on an event that will never be set.
template <typename Queue, typename Fence, typename Event, typename Wait>
bool WaitForQueueOperation(Queue& queue, Fence& fence, uint64_t value, Event event, Wait wait) {
  if (queue.Signal(&fence, value) < 0 || fence.SetEventOnCompletion(value, event) < 0) {
    return false;
  }
  return wait(event);
}

}  // namespace rex::graphics::d3d12
