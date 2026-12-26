/**
 * @file        tests/unit/graphics/n3_vertex_batch_test.cpp
 * @brief       Regression tests for vertex buffer residency publication.
 * @license     BSD 3-Clause License. See LICENSE in the project root.
 */

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "graphics/vulkan/n3_vertex_batch.h"

namespace {

using rex::graphics::vulkan::n3::VertexBatch;
using Ranges = std::vector<VertexBatch::Range>;

struct FakeMemory {
  bool success = true;
  std::vector<Ranges> calls;

  bool RequestRange(uint32_t address, uint32_t size) {
    calls.push_back({{address, size}});
    return success;
  }

  bool RequestRanges(const VertexBatch::Range* ranges, uint32_t count) {
    calls.emplace_back(ranges, ranges + count);
    return success;
  }
};

struct Draw {
  struct Slot {
    uint32_t address = 0;
    uint32_t size = 0;
  };
  FakeMemory memory;
  std::array<Slot, 96> slots{};
  std::array<uint64_t, 2> synced{};
  VertexBatch batch;

  explicit Draw(bool grouped) : batch(grouped, nullptr) {}

  bool Add(uint32_t slot, uint32_t address, uint32_t size) {
    return batch.Add(slot, address, size, memory, slots, synced.data());
  }

  bool Flush() { return batch.Flush(memory, slots, synced.data()); }
};

}  // namespace

TEST_CASE("Grouped uploads preserve gaps and publish only after success",
          "[graphics][n3_vertex_batch]") {
  Draw draw(true);
  REQUIRE(draw.Add(63, 0x100, 4));
  REQUIRE(draw.Add(64, 0x200, 8));
  CHECK(draw.memory.calls.empty());
  CHECK(draw.synced[0] == 0);
  CHECK(draw.synced[1] == 0);
  REQUIRE(draw.Flush());
  REQUIRE(draw.memory.calls.size() == 1);
  CHECK(draw.memory.calls[0] == Ranges{{0x400, 16}, {0x800, 32}});
  CHECK(draw.synced[0] == (uint64_t{1} << 63));
  CHECK(draw.synced[1] == 1);
  CHECK(draw.slots[63].address == 0x100);
  CHECK(draw.slots[64].size == 8);
  REQUIRE(draw.Flush());
  CHECK(draw.memory.calls.size() == 1);
}

TEST_CASE("A rejected batch preserves old slots and can be retried", "[graphics][n3_vertex_batch]") {
  Draw draw(true);
  draw.synced[0] = 1;
  draw.slots[3] = {23, 45};
  draw.memory.success = false;
  REQUIRE(draw.Add(3, 100, 9));
  REQUIRE(draw.Add(65, 200, 11));
  CHECK_FALSE(draw.Flush());
  CHECK(draw.synced[0] == 1);
  CHECK(draw.synced[1] == 0);
  CHECK(draw.slots[3].address == 23);
  CHECK(draw.slots[3].size == 45);
  CHECK(draw.slots[65].address == 0);
  draw.memory.success = true;
  REQUIRE(draw.Add(3, 100, 9));
  REQUIRE(draw.Add(65, 200, 11));
  REQUIRE(draw.Flush());
  REQUIRE(draw.memory.calls.size() == 2);
  CHECK(draw.memory.calls[0] == draw.memory.calls[1]);
  CHECK(draw.synced[0] == 9);
  CHECK(draw.synced[1] == 2);
}

TEST_CASE("A full batch is committed before the next request", "[graphics][n3_vertex_batch]") {
  Draw draw(true);
  for (uint32_t slot = 0; slot < 8; ++slot) {
    REQUIRE(draw.Add(slot, 16 * slot, 8));
  }
  REQUIRE(draw.memory.calls.size() == 1);
  CHECK(draw.memory.calls[0].size() == 8);
  CHECK(draw.synced[0] == 0xff);
  REQUIRE(draw.Add(8, 128, 8));
  draw.memory.success = false;
  CHECK_FALSE(draw.Flush());
  CHECK(draw.synced[0] == 0xff);
  CHECK(draw.slots[8].address == 0);
}

TEST_CASE("Single requests preserve the largest legal fetch fields", "[graphics][n3_vertex_batch]") {
  Draw draw(false);
  REQUIRE(draw.Add(95, 0x3fffffff, 0x00ffffff));
  REQUIRE(draw.memory.calls.size() == 1);
  CHECK(draw.memory.calls[0] == Ranges{{0xfffffffc, 0x03fffffc}});
  CHECK(draw.slots[95].address == 0x3fffffff);
  CHECK(draw.slots[95].size == 0x00ffffff);
  CHECK(draw.synced[1] == (uint64_t{1} << 31));
  CHECK_FALSE(draw.Add(96, 0, 1));
  CHECK_FALSE(draw.Add(2, 0x40000000, 1));
  CHECK_FALSE(draw.Add(3, 0, 0x01000000));
  REQUIRE(draw.Flush());
  CHECK(draw.memory.calls.size() == 1);
}
