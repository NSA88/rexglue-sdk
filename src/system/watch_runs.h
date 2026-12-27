#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

namespace rex::memory::watch_detail {

// Caller holds the memory critical region. Page intervals are inclusive.
constexpr uint64_t Mask(uint32_t first, uint32_t last, uint32_t block) {
  const uint64_t low = block == (first >> 6) ? UINT64_MAX << (first & 63) : UINT64_MAX;
  const uint64_t high = block == (last >> 6) ? UINT64_MAX >> (63 - (last & 63)) : UINT64_MAX;
  return low & high;
}

template <typename Bits>
bool AllWatched(uint32_t first, uint32_t last, Bits bits) {
  for (uint32_t block = first >> 6; block <= (last >> 6); ++block) {
    const auto mask = Mask(first, last, block);
    if ((bits(block) & mask) != mask) return false;
  }
  return true;
}

// Only watched, guest-writable pages require a protection change. Visit a gap
// only if it can join two runs, and never span a guest protection boundary.
template <typename Bits, typename Writable, typename Emit>
void UnprotectRuns(uint32_t first, uint32_t last, Bits bits, Writable writable, Emit emit) {
  constexpr uint32_t kMaxMergedGap = 16;
  uint32_t start = UINT32_MAX;
  uint32_t end = 0;
  auto flush = [&] {
    if (start != UINT32_MAX) emit(start, end);
    start = UINT32_MAX;
  };
  for (uint32_t block = first >> 6; block <= (last >> 6); ++block) {
    uint64_t watched = bits(block) & Mask(first, last, block);
    while (watched) {
      const uint32_t page = block * 64 + std::countr_zero(watched);
      watched &= watched - 1;
      if (!writable(page)) {
        flush();
        continue;
      }
      if (start != UINT32_MAX && page - end > 1) {
        if (page - end - 1 > kMaxMergedGap) {
          flush();
        } else {
          for (uint32_t i = end + 1; i < page; ++i) {
            if (!writable(i)) {
              flush();
              break;
            }
          }
        }
      }
      if (start == UINT32_MAX) start = page;
      end = page;
    }
  }
  flush();
}

}  // namespace rex::memory::watch_detail
