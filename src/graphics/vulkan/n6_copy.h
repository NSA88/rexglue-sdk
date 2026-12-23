// Private Fable II Vulkan work planning. No state persists across GPU submissions.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace rex::graphics::vulkan::n6_copy {

inline bool ReadSwitch(const char* name) {
#if defined(_MSC_VER)
  char value[2] = {};
  size_t size = 0;
  return ::getenv_s(&size, value, sizeof(value), name) == 0 && size == 2 && value[0] == '1';
#else
  const char* value = std::getenv(name);
  return value && value[0] == '1' && value[1] == '\0';
#endif
}

inline bool Enabled() {
  static const bool enabled = ReadSwitch("FABLE_N6_COPY");
  return enabled;
}

struct Stats {
  uint64_t dispatches = 0, dispatches_saved = 0;
  uint64_t binds_saved = 0, pushes_saved = 0;
  uint64_t plans_saved = 0, upload_bytes = 0, upload_bytes_saved = 0;
};

inline Stats* Measure() {
  static const bool enabled = ReadSwitch("FABLE_N6_COPY_STATS");
  static thread_local Stats stats;
  return enabled ? &stats : nullptr;
}

// A dump shader uses only (first + y * pitch + x) and the sample within
// the tile. Collapse consecutive complete tile runs of this one source into
// a single row. Never flatten gaps, wrapped push constants or shifted sources.
// Each tile is an integral number of groups on both axes. 65535 is Vulkan's
// guaranteed minimum maxComputeWorkGroupCount[0].
template <typename Dispatch>
uint32_t Combine(Dispatch* work, uint32_t count, uint32_t pitch, uint32_t base,
                 uint32_t shift, uint32_t groups_x_per_tile, uint32_t tile_count) {
  if (count < 2 || shift || !pitch || !groups_x_per_tile || base >= tile_count) return count;
  uint64_t total = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const auto& d = work[i];
    if (!d.height_tiles || !d.width_tiles || d.width_tiles > pitch ||
        (d.height_tiles > 1 && d.width_tiles != pitch) ||
        d.offset != uint64_t(work[0].offset) + total) return count;
    total += uint64_t(d.height_tiles) * d.width_tiles;
    if (uint64_t(work[0].offset) + total > tile_count || total * groups_x_per_tile > 65535) {
      return count;
    }
  }
  work[0].width_tiles = uint32_t(total);
  work[0].height_tiles = 1;
  return 1;
}

}  // namespace rex::graphics::vulkan::n6_copy
