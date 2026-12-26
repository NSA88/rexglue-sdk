// Coverage for the OpenCode recording-aware variant of himdo/rexglue-sdk #75.
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include "graphics/vulkan/n1_index_binding.h"

TEST_CASE("Direct guest index reuse stops on a recording or buffer change", "[index_buffer]") {
  rex::graphics::vulkan::n1::IndexBinding<uint64_t> state;
  int recording = 0, other = 0;
  state.Reset(true);
  state.BeginRecording(&recording, true);
  auto direct = [&](uint32_t width, uint64_t address) {
    return state.Prepare(&recording, true, 1, width, address, 300, 1u << 29);
  };
  auto first = direct(2, 0x1000);
  CHECK(first.bind);
  CHECK(first.offset == 0);
  CHECK(first.first_index == 0x800);
  CHECK_FALSE(direct(2, 0x2000).bind);
  CHECK(direct(4, 0x2000).bind);
  CHECK_FALSE(direct(4, 0x3000).bind);
  CHECK(state.Prepare(&recording, false, 2, 4, 16, 300, 4096).bind);
  CHECK(direct(4, 0x3000).bind);
  CHECK(state.Prepare(&other, true, 1, 4, 16, 300, 4096).bind);
  CHECK(direct(4, 0x3000).bind);
  state.BeginRecording(&recording, true);
  CHECK(direct(4, 0x3000).bind);
  CHECK(state.TakeCounters().skipped == 2);
  state.Reset(false);
  state.BeginRecording(&recording, false);
  CHECK(direct(2, 0x2000).offset == 0x2000);
  CHECK(direct(2, 0x2000).bind);
}

TEST_CASE("Unsafe index regions retain their original offset", "[index_buffer]") {
  rex::graphics::vulkan::n1::IndexBinding<uint64_t> state;
  state.Reset(true);
  state.BeginRecording(&state, false);
  auto original = [&](uint32_t width, uint64_t offset, uint32_t count, uint64_t capacity) {
    auto command = state.Prepare(&state, true, 1, width, offset, count, capacity);
    CHECK(command.bind);
    CHECK(command.first_index == 0);
    CHECK(command.offset == offset);
  };
  original(2, 12, 0, 2048);
  original(4, 2, 2, 2048);
  original(1, 16, 2, 2048);
  original(2, 2046, 2, 2048);
  original(2, UINT64_MAX - 1, 8, UINT64_MAX);
  original(2, uint64_t(UINT32_MAX) * 2, 300, 1ull << 40);
}
