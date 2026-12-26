#include "graphics/vulkan/pipeline_records.h"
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

TEST_CASE("Shared Vulkan cache retains other GPUs' records up to the first invalid record",
          "[pipeline_completion]") {
  using rex::graphics::vulkan::SelectPipelineRecords;
  // Zero marks a corrupt record, negative records need a different GPU.
  const std::vector<int> disk{-1, 2, -3, 4, 0, 5};
  auto records = disk;
  const auto valid = [](int v) { return v != 0; };
  const auto supported = [](int v) { return v > 0; };
  const size_t prefix = SelectPipelineRecords(records, valid, supported);
  REQUIRE(prefix == 4);
  CHECK(records == std::vector<int>{2, 4});
  records.assign(disk.begin(), disk.begin() + prefix);
  CHECK(SelectPipelineRecords(records, valid, [](int) { return false; }) == 4);
  CHECK(records.empty());
  records.assign(disk.begin(), disk.begin() + prefix);
  CHECK(SelectPipelineRecords(records, valid, [](int) { return true; }) == 4);
  CHECK(records == std::vector<int>{-1, 2, -3, 4});
  records = {0, 1};
  CHECK(SelectPipelineRecords(records, valid, supported) == 0);
  CHECK(records.empty());
  CHECK(SelectPipelineRecords(records, valid, supported) == 0);
}
