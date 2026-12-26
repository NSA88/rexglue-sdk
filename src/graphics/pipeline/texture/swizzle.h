#pragma once

#include <cstdint>

namespace rex::graphics::texture {

// Compose the four 3-bit guest selectors with the host view's component
// mapping. Pack the two constants and their reserved aliases alongside
// the four source channels. The maximum shift is 7 * 3.
constexpr uint32_t ComposeSwizzle(uint32_t guest, uint32_t format) {
  const uint32_t selectors = (format & 0xFFF) | (4u << 12) | (5u << 15) |
                             (4u << 18) | (5u << 21);
  uint32_t result = 0;
  for (uint32_t lane = 0; lane < 12; lane += 3) {
    const uint32_t index = (guest >> lane) & 7;
    result |= ((selectors >> (3 * index)) & 7) << lane;
  }
  return result;
}

}  // namespace rex::graphics::texture
