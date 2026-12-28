#include <array>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/watch_runs.h"

namespace {
using Runs = std::vector<std::pair<uint32_t, uint32_t>>;
namespace wd = rex::memory::watch_detail;

TEST_CASE("Sparse GPU watch ranges preserve every guest protection boundary", "[memory][watch]") {
  std::mt19937 rng(0x5C3E);
  for (unsigned trial = 0; trial < 4096; ++trial) {
    std::array<uint64_t, 4> bits{};
    std::array<bool, 256> writable{};
    const uint32_t first = rng() & 127;
    const uint32_t last = first + rng() % (256 - first);
    for (uint32_t i = 0; i < 256; ++i) {
      if ((rng() & 31) <= (trial & 31)) bits[i >> 6] |= uint64_t(1) << (i & 63);
      writable[i] = (trial & 32) || (rng() & 7);
    }

    // Reference the previous page-at-a-time algorithm, including its
    // precise 16-page limit on bridging writable holes.
    Runs expected, actual;
    uint32_t first_unwatched = UINT32_MAX;
    bool any = false;
    uint32_t start = UINT32_MAX, end = 0;
    for (uint32_t i = first; i <= last; ++i) {
      const bool watched = (bits[i >> 6] >> (i & 63)) & 1;
      any |= watched;
      if (!watched && first_unwatched == UINT32_MAX) first_unwatched = i;
      if (watched && writable[i]) {
        if (start == UINT32_MAX) start = i;
        end = i;
      } else if (start != UINT32_MAX && (!writable[i] || i - end > 16)) {
        expected.emplace_back(start, end);
        start = UINT32_MAX;
      }
    }
    if (start != UINT32_MAX) expected.emplace_back(start, end);
    auto block = [&](uint32_t i) { return bits.at(i); };
    REQUIRE(wd::FirstUnwatched(first, last, block) == first_unwatched);
    REQUIRE(wd::AnyWatched(first, last, block) == any);
    wd::UnprotectRuns(first, last, block, [&](uint32_t i) { return writable.at(i); },
                      [&](uint32_t a, uint32_t b) { actual.emplace_back(a, b); });
    REQUIRE(actual == expected);
  }
}

TEST_CASE("Streaming aliases clip 64-bit blocks and skip large unwatched gaps", "[memory][watch]") {
  CHECK(wd::Mask(0, 63, 0) == UINT64_MAX);
  CHECK(wd::Mask(63, 64, 0) == (uint64_t(1) << 63));
  CHECK(wd::Mask(63, 64, 1) == 1);
  CHECK(wd::Mask(127, 127, 1) == (uint64_t(1) << 63));
  for (uint32_t gap : {16u, 17u, 510u}) {
    unsigned checks = 0;
    Runs result;
    wd::UnprotectRuns(0, gap + 1, [gap](uint32_t b) {
      return (b == 0 ? uint64_t(1) : 0) |
             (b == (gap + 1) / 64 ? uint64_t(1) << ((gap + 1) & 63) : 0);
    }, [&](uint32_t) { ++checks; return true; },
       [&](uint32_t a, uint32_t b) { result.emplace_back(a, b); });
    CHECK(result.size() == (gap == 16 ? 1 : 2));
    CHECK(checks == (gap == 16 ? 18 : 2));
  }
}

TEST_CASE("Overlapping watches resume at the first changed page", "[memory][watch]") {
  std::array<uint64_t, 16> bits;
  bits.fill(UINT64_MAX);
  bits.front() &= ~uint64_t{1};
  bits.back() &= ~(uint64_t{1} << 62);
  unsigned reads = 0;
  auto block = [&](uint32_t i) { ++reads; return bits.at(i); };
  CHECK(wd::FirstUnwatched(1, 1023, block) == 1022);
  CHECK(reads == 16);
  CHECK(wd::FirstUnwatched(1, 1021, block) == UINT32_MAX);
  CHECK(wd::FirstUnwatched(0, 0, block) == 0);
  CHECK_FALSE(wd::AnyWatched(1022, 1022, block));
  CHECK(wd::AnyWatched(1022, 1023, block));
}
}  // namespace
