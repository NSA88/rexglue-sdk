#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#if defined(__SSSE3__) || defined(__AVX2__)
#include <tmmintrin.h>
#endif

namespace rex::graphics::command_stream {

inline uint32_t LoadWord(const void* ptr) {
  uint32_t value;
  std::memcpy(&value, ptr, sizeof(value));
  if constexpr (std::endian::native == std::endian::little) {
    value = std::byteswap(value);
  }
  return value;
}

// An indirect buffer is linear. Skip padding only at packet boundaries.
// The caller advances past the header(s), then the backend consumes the
// payload. Stop before any special or incomplete packet for normal dispatch.
struct Prefix {
  uint32_t headers;
  uint32_t first;
  uint32_t words;
};

inline Prefix ReadPrefix(const uint8_t* data, uint32_t available) {
  uint32_t skipped = 0;
  while (skipped < available) {
    const uint32_t header = LoadWord(data + skipped * sizeof(uint32_t));
    if (header == 0 || (header >> 30) == 2) {
      ++skipped;
      continue;
    }
    if ((header & 0xC0008000u) == 0) {
      const uint32_t words = (header >> 16) + 1;
      if (words < available - skipped) {
        return {skipped + 1, header & 0x7FFFu, words};
      }
    }
    break;
  }
  return {skipped, 0, 0};
}

// Vulkan treats this 3D state block as plain register writes. Preserve
// the per-word volatile stores used by WAIT_REG_MEM, including duplicates.
inline bool IsPlainState(uint32_t first, uint32_t words) {
  return first >= 0x2000u && first < 0x2400u && words && words <= 0x2400u - first;
}

inline void WriteState(volatile uint32_t* dest, const uint32_t* source, uint32_t words) {
  for (uint32_t i = 0; i < words; ++i) {
    dest[i] = LoadWord(source + i);
  }
}

// One texture fetch descriptor is six words, not eight. Return the exact
// changed lanes so partial writes retain vertex-pair invalidation granularity.
inline uint32_t UpdateSix(uint32_t* dest, const uint32_t* source) {
#if defined(__SSSE3__) || defined(__AVX2__)
  const auto swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const auto a = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source)), swap);
  const auto b = _mm_shuffle_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(source + 4)), swap);
  auto* lo = reinterpret_cast<__m128i*>(dest);
  auto* hi = reinterpret_cast<__m128i*>(dest + 4);
  const auto eq_a = _mm_cmpeq_epi32(a, _mm_loadu_si128(lo));
  const auto eq_b = _mm_cmpeq_epi32(b, _mm_loadl_epi64(hi));
  const uint32_t same = _mm_movemask_ps(_mm_castsi128_ps(eq_a)) |
                        (_mm_movemask_ps(_mm_castsi128_ps(eq_b)) << 4);
  const uint32_t changed = ~same & 63u;
  if (changed & 15u) _mm_storeu_si128(lo, a);
  if (changed & 48u) _mm_storel_epi64(hi, b);
  return changed;
#else
  uint32_t changed = 0;
  for (uint32_t i = 0; i < 6; ++i) {
    const auto value = LoadWord(source + i);
    if (dest[i] != value) {
      dest[i] = value;
      changed |= 1u << i;
    }
  }
  return changed;
#endif
}

}  // namespace rex::graphics::command_stream
