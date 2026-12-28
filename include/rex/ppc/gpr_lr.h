// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <rex/ppc/context.h>
#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace rex::ppc {
// Xbox 360 GPR/LR helper ABI. Preserve the actual guest frame: unwinding
// and guest code can inspect or modify it between save and restore.
// Returns false without touching state if the caller needs mapped accesses.
template <unsigned First, bool Restore>
inline bool try_gpr_lr(PPCContext& ctx, uint8_t* base) {
  static_assert(First >= 14 && First <= 31);
  static_assert(sizeof(PPCRegister) == 8);
  static_assert(offsetof(PPCContext, r31) == offsetof(PPCContext, r14) + 17 * 8);
  constexpr size_t bytes = (32 - First) * 8;
  const uint32_t sp = ctx.r1.u32;
  // Only private, aligned, flat guest RAM. Keep the guest helper on
  // page splits (guard pages), MMIO, physical aliases and wraparound.
  const uint32_t low = sp - uint32_t(bytes + 8);
  if ((sp & 7) || sp > 0x7f000000u || sp < bytes + 8 || ((low ^ (sp - 5)) >> 12) || low < 0x10000u)
    return false;
  auto* frame = base + low;
  auto* regs = reinterpret_cast<uint8_t*>(&ctx) + offsetof(PPCContext, r14) + (First - 14) * 8;
  const auto* src = Restore ? frame : regs;
  auto* dst = Restore ? regs : frame;
  size_t offset = 0;
#if defined(__AVX2__)
  const auto flip = _mm_setr_epi8(7,6,5,4,3,2,1,0,15,14,13,12,11,10,9,8);
  for (; offset + 32 <= bytes; offset += 32) {
    __m256i v;
    std::memcpy(&v, src + offset, sizeof(v));
    v = _mm256_shuffle_epi8(v, _mm256_broadcastsi128_si256(flip));
    std::memcpy(dst + offset, &v, sizeof(v));
  }
  if constexpr ((bytes & 16) != 0) {
    __m128i v;
    std::memcpy(&v, src + offset, sizeof(v));
    v = _mm_shuffle_epi8(v, flip);
    std::memcpy(dst + offset, &v, sizeof(v));
    offset += 16;
  }
#endif
  for (; offset < bytes; offset += 8) {
    uint64_t word;
    std::memcpy(&word, src + offset, sizeof(word));
    word = __builtin_bswap64(word);
    std::memcpy(dst + offset, &word, sizeof(word));
  }
  // The slot at SP-8 contains only four bytes. SP-4 is caller-owned.
  if constexpr (Restore) {
    uint32_t lr;
    std::memcpy(&lr, frame + bytes, sizeof(lr));
    ctx.r12.u64 = __builtin_bswap32(lr);
    ctx.lr = ctx.r12.u64;
  } else {
    const auto lr = __builtin_bswap32(ctx.r12.u32);
    std::memcpy(frame + bytes, &lr, sizeof(lr));
  }
  return true;
}
}  // namespace rex::ppc
