// Private Fable II Vulkan command processor helper. No commands or bindings
// are retained across draws. The optional empty set lives in the same permanent
// descriptor pool as shared memory, and therefore outlives every submission.
#pragma once

#include <bit>
#include <cstdint>
#include <cstdlib>

namespace rex::graphics::vulkan::n6 {

inline bool DrawEnabled() {
#if defined(_MSC_VER)
  char value[2] = {};
  size_t size = 0;
  return ::getenv_s(&size, value, sizeof(value), "FABLE_N6_DRAW") == 0 &&
         size == 2 && value[0] == '1';
#else
  const char* value = std::getenv("FABLE_N6_DRAW");
  return value && value[0] == '1' && value[1] == '\0';
#endif
}

struct DrawStats {
  uint64_t original_binds = 0;
  uint64_t candidates = 0;
  uint64_t via_empty = 0;
  uint64_t via_vertex = 0;
};

template <typename Set>
struct DescriptorBatch {
  const void* owner = nullptr;
  Set empty = {};
  DrawStats stats{};

  // Set 0 holds shared memory, 1 constants, 2 vertex textures, 3 pixel
  // textures. Join the two runs [0..1] or [1], then [3], from this draw only.
  // Never inspect a handle for an absent vertex set: it may be uninitialized.
  template <typename Emit>
  bool TryBind(const void* context, uint32_t needed, uint32_t pending, uint32_t valid,
               bool empty_layout, const Set* sets, bool log, Emit emit) {
    if (!owner || owner != context) return false;
    if (log) stats.original_binds += std::popcount(pending & ~(pending << 1));
    if (pending != 0b1010 && pending != 0b1011) return false;
    if (log) ++stats.candidates;

    // Require exact agreement between the active pipeline layout and the
    // requested sets. A real, unchanged vertex set must still be valid.
    if (needed != (empty_layout ? 0b1011u : 0b1111u) || (valid & needed) != needed) {
      return false;
    }
    const Set vertex = empty_layout ? empty : sets[2];
    const uint32_t first = (pending & 1) ? 0 : 1;
    if (!sets[1] || !vertex || !sets[3] || (!first && !sets[0])) return false;
    const Set merged[4] = {first ? Set{} : sets[0], sets[1], vertex, sets[3]};
    // CmdVkBindDescriptorSets copies handles and dynamic offsets immediately.
    // The empty layout has no bindings; only constants have dynamic offsets.
    emit(first, 4 - first, merged + first);
    if (log) ++(empty_layout ? stats.via_empty : stats.via_vertex);
    return true;
  }
};

}  // namespace rex::graphics::vulkan::n6
