/**
 * @file        tests/unit/graphics/d3d12_pipeline_storage_test.cpp
 * @brief       Device-independent tests for the D3D12 storage queues.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <array>
#include <cstdint>
#include <deque>

#include <catch2/catch_test_macros.hpp>

#include "graphics/d3d12/pipeline_storage.h"
#include "graphics/d3d12/queue_fence.h"

namespace storage = rex::graphics::d3d12::storage;

TEST_CASE("D3D12 storage preserves pending flushes across submissions",
          "[graphics][d3d12_storage_queue]") {
  bool dirty = true;
  bool pending = false;
  CHECK(storage::RequestFlush(dirty, pending));
  CHECK_FALSE(dirty);
  CHECK(pending);
  CHECK_FALSE(storage::RequestFlush(dirty, pending));
  CHECK(pending);
  dirty = true;
  CHECK_FALSE(storage::RequestFlush(dirty, pending));
  CHECK_FALSE(dirty);
  CHECK(pending);
}

TEST_CASE("D3D12 storage consumes work before waiting or stopping",
          "[graphics][d3d12_storage_queue]") {
  const uint32_t shader = 42;
  for (unsigned flags = 0; flags < 32; ++flags) {
    CAPTURE(flags);
    const bool has_shader = flags & 1;
    const bool has_pipeline = flags & 2;
    const bool request_shaders = flags & 4;
    const bool request_pipelines = flags & 8;
    const bool stopping = flags & 16;
    std::deque<const uint32_t*> shaders;
    std::deque<uint32_t> pipelines;
    if (has_shader) shaders.push_back(&shader);
    if (has_pipeline) pipelines.push_back(17);
    bool flush_shaders = request_shaders;
    bool flush_pipelines = request_pipelines;
    storage::WriteBatch<uint32_t, uint32_t> work;
    const auto action = work.Take(shaders, pipelines, flush_shaders, flush_pipelines, stopping);
    if (has_shader || has_pipeline || request_shaders || request_pipelines) {
      CHECK(action == storage::Action::kProcess);
    } else {
      CHECK(action == (stopping ? storage::Action::kStop : storage::Action::kWait));
    }
    CHECK(shaders.empty());
    CHECK(pipelines.empty());
    CHECK(work.shader == (has_shader ? &shader : nullptr));
    CHECK(work.write_pipeline == has_pipeline);
    if (has_pipeline) CHECK(work.pipeline == 17);
    CHECK(work.flush_shaders == (request_shaders && !has_shader));
    CHECK(work.flush_pipelines == (request_pipelines && !has_pipeline));
    CHECK(flush_shaders == (request_shaders && has_shader));
    CHECK(flush_pipelines == (request_pipelines && has_pipeline));
  }
}

TEST_CASE("D3D12 shutdown drains unequal queues and retains pipeline bytes",
          "[graphics][d3d12_storage_queue]") {
  using Record = std::array<uint8_t, 4>;
  const uint32_t first = 41;
  const uint32_t last = 42;
  const Record record{0xff, 0x00, 0xaa, 0x55};
  std::deque<const uint32_t*> shaders{&first, &last};
  std::deque<Record> pipelines{record};
  bool flush_shaders = true;
  bool flush_pipelines = true;
  storage::WriteBatch<uint32_t, Record> work;
  auto take = [&]() { return work.Take(shaders, pipelines, flush_shaders, flush_pipelines, true); };
  REQUIRE(take() == storage::Action::kProcess);
  CHECK(work.shader == &first);
  CHECK(work.write_pipeline);
  CHECK(work.pipeline == record);
  REQUIRE(take() == storage::Action::kProcess);
  CHECK(work.shader == &last);
  CHECK_FALSE(work.write_pipeline);
  CHECK(work.flush_pipelines);
  CHECK_FALSE(work.flush_shaders);
  REQUIRE(take() == storage::Action::kProcess);
  CHECK(work.shader == nullptr);
  CHECK_FALSE(work.flush_pipelines);
  CHECK(work.flush_shaders);
  CHECK(take() == storage::Action::kStop);
}

TEST_CASE("D3D12 waits only after signal and registration both succeeded",
          "[graphics][d3d12_fence]") {
  struct Fence {
    int32_t result = 0;
    uint64_t value = 0;
    int event = 0;
    int32_t SetEventOnCompletion(uint64_t v, int e) {
      value = v;
      event = e;
      return result;
    }
  } fence;
  struct Queue {
    int32_t result = 0;
    uint64_t value = 0;
    int32_t Signal(Fence*, uint64_t v) {
      value = v;
      return result;
    }
  } queue;
  constexpr uint64_t serial = (uint64_t(1) << 34) + 77;
  int waited = 0;
  bool wait_success = true;
  auto submit = [&]() {
    return rex::graphics::d3d12::WaitForQueueOperation(
        queue, fence, serial, 12, [&](int e) {
          waited = e;
          return wait_success;
        });
  };
  SECTION("S_OK is zero") {
    CHECK(submit());
    CHECK(queue.value == serial);
    CHECK(fence.value == serial);
    CHECK(fence.event == 12);
    CHECK(waited == 12);
  }
  SECTION("failed signal never registers an event") {
    queue.result = -1;
    CHECK_FALSE(submit());
    CHECK(fence.event == 0);
    CHECK(waited == 0);
  }
  SECTION("failed registration never waits") {
    fence.result = -1;
    CHECK_FALSE(submit());
    CHECK(fence.event == 12);
    CHECK(waited == 0);
  }
  SECTION("a failed host wait leaves the operation pending") {
    wait_success = false;
    CHECK_FALSE(submit());
    CHECK(waited == 12);
  }
}
