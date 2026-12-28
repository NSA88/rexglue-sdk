// BSD-3-Clause. See LICENSE in the project root.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "graphics/edram_dump.h"
#include "graphics/gamma_update.h"

namespace rex::graphics {

TEST_CASE("EDRAM dump constants reproduce both unsigned tile coordinates", "[graphics]") {
  using namespace edram_dump;
  uint64_t checked = 0;
  for (uint32_t pitch = 1; pitch < kPitchCount; ++pitch) {
    const auto divider = kDividers[pitch];
    const uint32_t pitches = PackPitches((pitch << 10) | 1023u, divider);
    const uint32_t offsets = PackOffsets(4095u | (2047u << 12), divider);
    REQUIRE((pitches & 1023u) == 1023u);
    REQUIRE(((pitches >> 10) & 1023u) == pitch);
    REQUIRE((offsets & 0x7FFFFFu) == 0x7FFFFFu);
    // Decode the wire format independently of the CPU packing helpers.
    const uint32_t m = (pitches >> 20) + 4096u;
    const uint32_t shift = offsets >> 27;
    REQUIRE(shift >= 12);
    REQUIRE(shift <= 22);
    for (uint32_t n = 0; n < kIndexLimit; ++n) {
      const uint32_t row = (n * m) >> shift;
      const uint32_t column = n - row * pitch;
      if (row != n / pitch || column != n % pitch) {
        CAPTURE(pitch, n, row, column);
        FAIL("Changed EDRAM source address");
      }
      ++checked;
    }
  }
  REQUIRE(checked == 4190208);
}

TEST_CASE("EDRAM dispatch fallback and shift are part of offset cache identity", "[graphics]") {
  using namespace edram_dump;
  constexpr auto d = kDividers[17];
  for (uint32_t base = 1; base < 2048; ++base) {
    const uint32_t first = base | (base << 12);
    REQUIRE((PackOffsets(first - 1, d) >> 27) == 0);
    REQUIRE((PackOffsets(first, d) >> 27) == d.shift);
    REQUIRE((PackOffsets(first + 2048, d) >> 27) == d.shift);
  }
  REQUIRE((PackOffsets(2049, d) >> 27) == 0);
  REQUIRE(PackOffsets(0, kDividers[16]) != PackOffsets(0, kDividers[17]));
  REQUIRE(PackOffsets(0, kDividers[0]) == 0);
}

TEST_CASE("Gamma writes invalidate only enabled channels with new contents", "[graphics]") {
  using namespace gamma_update;
  for (uint32_t mask = 0; mask < 8; ++mask) {
    uint32_t entry = 0xD2345678u;
    const uint32_t original = entry;
    uint32_t expected = entry;
    const uint32_t input = 0x2BADF00Du;
    for (uint32_t c = 0; c < 3; ++c) {
      if (mask & (1u << c)) {
        const uint32_t bits = 1023u << (10 * c);
        expected = (expected & ~bits) | (input & bits);
      }
    }
    REQUIRE(Color(entry, input, mask) == (expected != original));
    REQUIRE(entry == expected);
    REQUIRE_FALSE(Color(entry, input ^ 0xC0000000u, mask));
    REQUIRE(entry == expected);
  }
  uint32_t entry = 0;
  REQUIRE(Sequential(entry, 0xFFFF, 0));
  REQUIRE(entry == 0x3FF00000u);
  REQUIRE_FALSE(Sequential(entry, 0xFFC0, 0));
  REQUIRE(Sequential(entry, 0x0040, 1));
  REQUIRE(Sequential(entry, 0x0080, 2));
  REQUIRE(entry == 0x3FF00402u);
  entry = 0;
  REQUIRE_FALSE(Piecewise(entry, 0x003F003Fu));
  REQUIRE(Piecewise(entry, 0xFFFF007Fu));
  REQUIRE(entry == 0xFFC00040u);
  REQUIRE_FALSE(Piecewise(entry, 0xFFC00040u));
  REQUIRE(Piecewise(entry, 0xFFC00000u));
  REQUIRE(Piecewise(entry, 0xFF800000u));
}

}  // namespace rex::graphics
