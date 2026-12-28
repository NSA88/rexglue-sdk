/**
 * @file        src/graphics/vertex_buffer_residency.h
 * @brief       Bit masks for the vertex buffer residency bits of
 *              Vulkan and D3D12 (vertex_buffers_in_sync_)
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * Adapted from darokk's and NSA88's Fable II Vulkan work
 * (darokk/rexglue-sdk@d6e72d4, himdo/Fable-2-Recomp#301).
 */

#pragma once

#include <bit>
#include <cstdint>

namespace rex::graphics {

// One bit per vertex fetch slot (96 of them), 64 slots in each word: slot i is
// bit i & 63 of word i >> 6.

// The bits of word that lie in the slot range [first, last] (first <= last).
// Zero if the word holds none of them.
constexpr uint64_t VertexFetchRangeWordMask(uint32_t word, uint32_t first, uint32_t last) {
  if (word < first >> 6 || word > last >> 6) {
    return 0;
  }
  uint64_t bits = UINT64_MAX;
  if (word == first >> 6) {
    bits &= UINT64_MAX << (first & 63);
  }
  if (word == last >> 6 && (last & 63) != 63) {
    bits &= (uint64_t(1) << ((last & 63) + 1)) - 1;
  }
  return bits;
}

// Shader::ConstantRegisterMap::vertex_fetch_bitmap has 32 slots in each of its
// words. The slots of bitmap word bitmap_index (its bits in used) whose bits in
// in_sync are clear: those a draw still has to check.
constexpr uint32_t VertexFetchSlotsOutOfSync(const uint64_t* in_sync, uint32_t bitmap_index,
                                             uint32_t used) {
  const uint32_t synced = uint32_t(in_sync[bitmap_index >> 1] >> ((bitmap_index & 1) * 32));
  return used & ~synced;
}

// Inspect only the next missing slot. Re-read the mask after each request
// in case the submission boundary invalidated higher slots in this word.
inline bool NextVertexFetchSlot(const uint64_t* in_sync, uint32_t bitmap_index,
                                uint32_t& remaining, uint32_t& bit_index) {
  const uint32_t missing = VertexFetchSlotsOutOfSync(in_sync, bitmap_index, remaining);
  if (!missing) {
    return false;
  }
  bit_index = std::countr_zero(missing);
  const uint32_t bit = uint32_t(1) << bit_index;
  remaining &= ~(bit | (bit - 1));
  return true;
}

}  // namespace rex::graphics
