// Private Fable II Vulkan command processor helper. Inputs are guest packet
// words, not shader floats. Preserve NaN payloads, signed zeroes and denormals.
#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace rex::graphics::vulkan::n5 {

inline bool FxEnabled() {
#if defined(_MSC_VER)
  char value[2] = {};
  size_t size = 0;
  return ::getenv_s(&size, value, sizeof(value), "FABLE_N5_FX") == 0 &&
         size == 2 && value[0] == '1';
#else
  const char* value = std::getenv("FABLE_N5_FX");
  return value && value[0] == '1' && value[1] == '\0';
#endif
}

struct ConstantStats {
  uint64_t packets = 0;
  uint64_t changed = 0;
  uint64_t kept_vertex = 0;
  uint64_t kept_pixel = 0;
};

constexpr uint32_t kStageWords = 256 * 4;

// Usage bits cover entire float4 registers. A component write to any used
// register invalidates its stage. The map is the same one used when packing
// constants for the current draw. UpdateBindings handles later map changes.
inline bool Used(const uint64_t* map, uint32_t word) {
  return (map[word >> 8] >> ((word >> 2) & 63)) & 1;
}

// Return whether a *used* word changed. Even unused or already dirty stages
// receive every word: the guest and later shaders must see the latest values.
// The command ring and the register file are disjoint.
inline bool WriteStage(uint32_t* dst, const uint32_t* src, uint32_t first,
                       uint32_t count, const uint64_t* map, bool clean, bool& changed) {
  uint32_t i = 0;
  bool dirty = false;
  auto write_word = [&]() {
    uint32_t word;
    std::memcpy(&word, src + i, sizeof(word));
    word = std::byteswap(word);
    if (dst[i] != word) {
      changed = true;
      dirty = clean && Used(map, first + i);
      dst[i] = word;
    }
    ++i;
  };

#if defined(__AVX2__)
  // A packet may start at Y/Z/W, and may split at a ring wrap. Only vectorize
  // complete pairs of float4s; the first or last few components stay scalar.
  while (i < count && ((first + i) & 3) && !dirty) {
    write_word();
  }
  const auto reverse = _mm256_broadcastsi128_si256(
      _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
  for (; !dirty && i + 8 <= count; i += 8) {
    const auto incoming = _mm256_shuffle_epi8(
        _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + i)), reverse);
    auto* out = reinterpret_cast<__m256i*>(dst + i);
    const auto equal = _mm256_cmpeq_epi32(incoming, _mm256_loadu_si256(out));
    const auto same = _mm256_movemask_ps(_mm256_castsi256_ps(equal));
    if (same != 255) {
      _mm256_storeu_si256(out, incoming);
      changed = true;
      dirty = clean && (((same & 15) != 15 && Used(map, first + i)) ||
                        ((same & 240) != 240 && Used(map, first + i + 4)));
    }
  }
#endif
  while (i < count && !dirty) {
    write_word();
  }
  // From the first relevant difference onward no further comparisons are
  // needed for this stage. No guest word is fetched twice.
  for (; i < count; ++i) {
    uint32_t word;
    std::memcpy(&word, src + i, sizeof(word));
    dst[i] = std::byteswap(word);
  }
  return dirty;
}

// first is relative to VS c0.x. Packet bounds are checked by the caller.
// The legacy usage test only runs for telemetry, never for a draw decision.
template <uint32_t Vertex, uint32_t Pixel, class RangeUsed>
inline uint32_t WritePacket(uint32_t* dst, const uint32_t* src, uint32_t first,
                            uint32_t count, uint32_t clean, const uint64_t* vs,
                            const uint64_t* ps, ConstantStats* stats, RangeUsed range_used) {
  const uint32_t v = first < kStageWords ? std::min(count, kStageWords - first) : 0;
  const uint32_t p = count - v;
  bool changed = false;
  uint32_t dirty = 0;
  if (v && WriteStage(dst, src, first, v, vs, clean & Vertex, changed)) {
    dirty |= Vertex;
  }
  if (p && WriteStage(dst + v, src + v, first + v - kStageWords, p, ps,
                      clean & Pixel, changed)) {
    dirty |= Pixel;
  }
  if (stats) {
    ++stats->packets;
    if (changed) {
      ++stats->changed;
      if (v && (clean & ~dirty & Vertex) && range_used(vs, first / 4, (first + v - 1) / 4)) {
        ++stats->kept_vertex;
      }
      if (p && (clean & ~dirty & Pixel) &&
          range_used(ps, (first + v - kStageWords) / 4, (first + count - 1 - kStageWords) / 4)) {
        ++stats->kept_pixel;
      }
    }
  }
  return dirty;
}

}  // namespace rex::graphics::vulkan::n5
