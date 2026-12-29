// Private Fable II Vulkan command processor helper. No commands or bindings
// are retained across draws. The optional empty set lives in the same permanent
// descriptor pool as shared memory, and therefore outlives every submission.
#pragma once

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
};

}  // namespace rex::graphics::vulkan::n6
