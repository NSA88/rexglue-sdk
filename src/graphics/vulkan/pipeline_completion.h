#pragma once

#include <atomic>

namespace rex::graphics::vulkan {

// A queued job has a single publisher. On failure, a discard-only shader
// must never be published as a usable pipeline. Clear the handle before
// releasing the flag read by GetPipelineAndLayoutByHandle. The next lookup
// can retry synchronously through ConfigurePipeline's existing null path.
// Ownership of the old handle passes to the deferred destruction queue.
template <typename Handle>
Handle FailPipelineCreation(std::atomic<Handle>& pipeline, std::atomic<bool>& placeholder) {
  Handle old = pipeline.exchange(Handle{}, std::memory_order_acq_rel);
  placeholder.store(false, std::memory_order_release);
  return old;
}

}  // namespace rex::graphics::vulkan
