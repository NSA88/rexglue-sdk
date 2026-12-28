// BSD-3-Clause. See LICENSE in the project root.
#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace rex::graphics::edram_dump {

// Shared wire format of the Vulkan and D3D12 dump shaders. Preserve both
// original low fields in each word. No extra root/push constants or PSOs.
constexpr uint32_t kMultiplierOffset = 20;
constexpr uint32_t kShiftOffset = 27;
constexpr uint32_t kBias = 4096;
constexpr uint32_t kPitchCount = 1024;
constexpr uint32_t kIndexLimit = 4096;

struct Divider {
  uint16_t biased_multiplier;
  uint8_t shift;
};

// n = (12-bit first + at most 2047 more tiles) - 11-bit source base.
// Restrict first - base to [0, 2048], so n is in [0, 4095]. For d > 0,
// s = 12 + ceil(log2 d), m = ceil(2^s / d), hence 4096 <= m < 8192.
// n*m fits in 25 bits and 0 <= n*m/2^s - n/d < 1/d for n < 4096.
// The rounded-up reciprocal cannot carry even remainder d-1 to the next row.
inline constexpr auto kDividers = [] {
  std::array<Divider, kPitchCount> entries{};
  for (uint32_t d = 1; d < kPitchCount; ++d) {
    const uint32_t shift = 12 + std::bit_width(d - 1);
    const uint32_t multiplier = ((1u << shift) + d - 1) / d;
    entries[d] = {uint16_t(multiplier - kBias), uint8_t(shift)};
  }
  return entries;
}();

constexpr uint32_t PackPitches(uint32_t pitches, Divider divider) {
  return (pitches & ((1u << kMultiplierOffset) - 1)) |
         (uint32_t(divider.biased_multiplier) << kMultiplierOffset);
}

constexpr uint32_t PackOffsets(uint32_t offsets, Divider divider) {
  // A dispatch spans at most one EDRAM period. The unsigned check rejects
  // both a wrapped owner (underflow) and a large shifted source. Those
  // dispatches retain the full-width shader path.
  const uint32_t first = offsets & 4095u;
  const uint32_t base = (offsets >> 12) & 2047u;
  const uint32_t shift = first - base <= 2048u ? divider.shift : 0;
  return (offsets & ((1u << kShiftOffset) - 1)) | (shift << kShiftOffset);
}

}  // namespace rex::graphics::edram_dump
