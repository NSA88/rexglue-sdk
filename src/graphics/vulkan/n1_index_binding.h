// Private, producer-side state. No Vulkan handles are retained by the replay worker here.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace rex::graphics::vulkan::n1 {

inline bool IndexReuseEnabled() {
#if defined(_MSC_VER)
  char value[8] = {};
  size_t size = 0;
  if (::getenv_s(&size, value, sizeof(value), "FABLE_N1_NO_INDEX") != 0) {
    return false;
  }
#else
  const char* value = std::getenv("FABLE_N1_NO_INDEX");
  if (!value) {
    return true;
  }
#endif
  return !value[0] || (value[0] == '0' && !value[1]);
}

struct IndexCommand {
  uint64_t offset;
  uint32_t first_index;
  bool bind;
};

struct IndexCounters {
  uint64_t eligible = 0;
  uint64_t skipped = 0;
};

// One producer records a single open deferred stream. A recycled stream can use
// exactly the same address, so BeginRecording always drops the previous binding.
template <typename Buffer>
class IndexBinding {
 public:
  void Reset(bool enabled) {
    EndRecording();
    enabled_ = enabled;
    logging_ = false;
    counters_ = {};
  }

  void BeginRecording(const void* recording, bool logging) {
    recording_ = recording;
    buffer_ = {};
    logging_ = logging;
    if (!logging) {
      counters_ = {};
    }
  }

  void EndRecording() {
    recording_ = nullptr;
    buffer_ = {};
  }

  bool enabled() const { return enabled_; }

  IndexCounters TakeCounters() {
    const auto result = counters_;
    counters_ = {};
    return result;
  }

  IndexCommand Prepare(const void* recording, bool direct, Buffer buffer, uint32_t width,
                       uint64_t offset, uint32_t count, uint64_t capacity) {
    // All non-candidates bind at their original offset. This also invalidates
    // a previous direct binding after a scratch, converted or built-in draw.
    const IndexCommand original{offset, 0, true};
    if (!direct || !recording || recording != recording_ || !buffer || !count ||
        (width != 2 && width != 4) || (offset & (width - 1)) || offset >= capacity ||
        uint64_t(count) * width > capacity - offset) {
      buffer_ = {};
      return original;
    }

    // firstIndex counts elements. Keep both start and end representable even
    // for a synthetic buffer larger than the current 512 MiB guest memory.
    const uint64_t first = offset >> (width == 2 ? 1 : 2);
    if (first > UINT32_MAX - count) {
      buffer_ = {};
      return original;
    }
    const bool reuse = enabled_ && buffer_ == buffer && width_ == width;
    if (logging_) {
      ++counters_.eligible;
      counters_.skipped += uint64_t(reuse);
    }
    if (!enabled_) {
      return original;
    }
    buffer_ = buffer;
    width_ = width;
    return {0, uint32_t(first), !reuse};
  }

 private:
  const void* recording_ = nullptr;
  Buffer buffer_ = {};
  uint32_t width_ = 0;
  bool enabled_ = false;
  bool logging_ = false;
  IndexCounters counters_;
};

}  // namespace rex::graphics::vulkan::n1
