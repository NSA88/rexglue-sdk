#include <rex/graphics/pipeline_creation_queue.h>
#include <functional>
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

TEST_CASE("A draw takes just its pipeline and keeps other priorities intact",
          "[graphics][pipeline_completion]") {
  using Jobs = rex::graphics::PipelineCreationQueue<int, std::less<int>>;
  for (int target = 0; target < 47; ++target) {
    Jobs jobs;
    for (int index = 0; index < 47; ++index) {
      jobs.push((index * 19) % 47);
    }
    int out = -1;
    auto requested = [target](int n) { return n == target; };
    REQUIRE(jobs.TakeRequested(out, requested));
    REQUIRE(out == target);
    CHECK_FALSE(jobs.TakeRequested(out, requested));
    REQUIRE(jobs.size() == 46);
    for (int other = 46; other >= 0; --other) {
      if (other != target) {
        REQUIRE(jobs.top() == other);
        jobs.pop();
      }
    }
  }
}

TEST_CASE("Pipeline wait ends when its worker returns even with unrelated work active",
          "[graphics][pipeline_completion]") {
  using Clock = std::chrono::steady_clock;
  rex::graphics::PipelineCreationQueue<int*, std::less<int*>> jobs;
  int wanted = 0, unrelated = 0;
  std::mutex mutex;
  std::unique_lock<std::mutex> lock(mutex);
  jobs.StartWorker(0, &unrelated);
  jobs.StartWorker(2, &wanted);
  CHECK_FALSE(jobs.WaitForWorker(lock, &wanted, Clock::now()));
  std::thread worker([&] {
    std::lock_guard<std::mutex> guard(mutex);
    jobs.FinishWorker(2);
  });
  const bool ready = jobs.WaitForWorker(lock, &wanted, Clock::now() + std::chrono::seconds(5));
  lock.unlock();
  worker.join();
  lock.lock();
  CHECK(ready);
  CHECK_FALSE(jobs.WaitForWorker(lock, &unrelated, Clock::now()));
  jobs.FinishWorker(0);
  CHECK(jobs.WaitForWorker(lock, &unrelated, Clock::now()));
}
