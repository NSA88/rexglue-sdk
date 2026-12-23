// Command-processor private. Group only requests from one draw, using the
// existing RequestRanges stack capacity. Never widen a guest fetch to a gap.
#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>
namespace rex::graphics::vulkan::n3 {
struct VertexStats {
  uint64_t ranges = 0, calls = 0, multiple = 0, failed = 0, samples = 0, sampled_ns = 0;
};
class VertexBatch {
 public:
  using Range = std::pair<uint32_t, uint32_t>;
  static constexpr uint32_t kMax = 8;
  VertexBatch(bool grouped, VertexStats* stats) : grouped_(grouped), stats_(stats) {}

  template <class Memory, class Slots>
  bool Add(uint32_t index, uint32_t address_words, uint32_t size_words,
           Memory& memory, Slots& slots, uint64_t* synced) {
    // The guest layout has 30 and 24 bits respectively. Do not truncate
    // unexpected values if that layout is changed by a future backend.
    if (index >= slots.size() || address_words > 0x3FFFFFFFu || size_words > 0x00FFFFFFu)
      return false;
    indices_[count_] = static_cast<uint8_t>(index);
    ranges_[count_++] = {address_words << 2, size_words << 2};
    return (grouped_ && count_ < kMax) || Flush(memory, slots, synced);
  }

  template <class Memory, class Slots>
  bool Flush(Memory& memory, Slots& slots, uint64_t* synced) {
    if (!count_) return true;
    const uint32_t n = count_;
    count_ = 0;
    using Clock = std::chrono::steady_clock;
    const bool sample = stats_ && (stats_->calls & 63) == 0;
    const auto start = sample ? Clock::now() : Clock::time_point{};
    const bool ok = n == 1 ? memory.RequestRange(ranges_[0].first, ranges_[0].second)
                           : memory.RequestRanges(ranges_.data(), n);
    if (stats_) {
      if (sample) {
        stats_->sampled_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now() - start).count();
        ++stats_->samples;
      }
      stats_->ranges += n;
      ++stats_->calls;
      stats_->multiple += n > 1;
      stats_->failed += !ok;
    }
    if (!ok) return false;
    // Publishing only after the combined request succeeds is essential:
    // on failure this group stays invalid and is retried by the next draw.
    for (uint32_t j = 0; j < n; ++j) {
      const auto i = indices_[j];
      slots[i].address = ranges_[j].first >> 2;
      slots[i].size = ranges_[j].second >> 2;
      synced[i >> 6] |= uint64_t(1) << (i & 63);
    }
    return true;
  }
 private:
  std::array<Range,kMax> ranges_;
  uint8_t indices_[kMax];
  uint32_t count_ = 0;
  bool grouped_;
  VertexStats* stats_;
};

// A query completed after a report must not inherit the meaning of its old
// slot in a different window. Preserve its total GPU time as plain draws.
template <size_t Slots>
class PassWindow {
 public:
  void Begin(uint32_t slot) { current_[slot] = true; }
  bool Current(uint32_t slot) const { return current_[slot]; }
  void Next() { current_.fill(false); }
 private:
  std::array<bool,Slots> current_{};
};
}  // namespace rex::graphics::vulkan::n3
