// BSD-3-Clause. See LICENSE in the project root.
#pragma once

#include <cstdint>

namespace rex::graphics::gamma_update {

// Only the effective LUT contents invalidate the host resource. Register
// cursors must still advance after identical and write-masked guest writes.
constexpr bool Store(uint32_t& entry, uint32_t value) {
  if (entry == value) return false;
  entry = value;
  return true;
}

constexpr bool Color(uint32_t& entry, uint32_t packed, uint32_t enable) {
  const uint32_t mask = ((enable & 1) ? 0x000003FFu : 0u) |
                        ((enable & 2) ? 0x000FFC00u : 0u) |
                        ((enable & 4) ? 0x3FF00000u : 0u);
  return Store(entry, (entry & ~mask) | (packed & mask));
}

constexpr bool Sequential(uint32_t& entry, uint32_t color, uint32_t component) {
  // Sequential writes are RGB, whereas the packed register is BGR from bit 0.
  const uint32_t channel = 2 - component;
  return Color(entry, (color >> 6) << (10 * channel), 1u << channel);
}

constexpr bool Piecewise(uint32_t& entry, uint32_t value) {
  // The six low bits of both the base and delta are hardwired to zero.
  return Store(entry, value & 0xFFC0FFC0u);
}

}  // namespace rex::graphics::gamma_update
