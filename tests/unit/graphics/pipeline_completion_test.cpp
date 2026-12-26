#include <atomic>
#include <cstdint>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "graphics/vulkan/pipeline_completion.h"

TEST_CASE("A failed pipeline job cannot publish its discard shader", "[pipeline_completion]") {
  using rex::graphics::vulkan::FailPipelineCreation;
  std::atomic<uint64_t> handle{42};
  std::atomic<bool> placeholder{true};
  uint64_t retired = 0;
  std::thread worker([&] { retired = FailPipelineCreation(handle, placeholder); });
  while (placeholder.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  auto handle_at_completion = handle.load(std::memory_order_acquire);
  worker.join();
  CHECK(handle_at_completion == 0);
  CHECK(retired == 42);
  CHECK(FailPipelineCreation(handle, placeholder) == 0);
  CHECK_FALSE(placeholder.load());
}

TEST_CASE("An empty Vulkan pipeline has no pending retirement", "[pipeline_completion]") {
  std::atomic<void*> handle{nullptr};
  std::atomic<bool> placeholder{false};
  CHECK(rex::graphics::vulkan::FailPipelineCreation(handle, placeholder) == nullptr);
  CHECK_FALSE(placeholder.load());
}
