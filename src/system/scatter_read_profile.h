// Per-request scatter diagnostics for the existing load profiler.
// The observer never dereferences guest memory or retains addresses across requests.
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <utility>

namespace rex::system::scatter_profile {

struct Request {
  uint64_t locked_us = 0;
  uint64_t transferred = 0;
  uint32_t segments = 0;
  uint32_t full_pages = 0;
  uint32_t adjacent_pairs = 0;
  uint32_t longest_run = 0;
  uint32_t short_reads = 0;

  // Called after each attempted segment, including the first failed one.
  // Guest adjacency alone does not establish that the pages can be merged.
  void Segment(uint32_t address, uint32_t requested, uint32_t actual, uint32_t page_size,
               bool success) {
    ++segments;
    if (success) {
      transferred += actual;
      short_reads += actual < requested;
    }
    if (!success || requested != page_size || actual != requested || address % page_size != 0) {
      run_ = 0;
      return;
    }
    ++full_pages;
    if (run_ && next_ == address) {
      ++run_;
      ++adjacent_pairs;
    } else {
      run_ = 1;
    }
    longest_run = std::max(longest_run, run_);
    next_ = uint64_t(address) + page_size;
  }

 private:
  uint64_t next_ = 0;
  uint32_t run_ = 0;
};

struct Totals {
  uint64_t calls = 0;
  uint64_t requested = 0;
  uint64_t transferred = 0;
  uint64_t segments = 0;
  uint64_t full_pages = 0;
  uint64_t adjacent_pairs = 0;
  uint32_t longest_run = 0;
  uint64_t short_reads = 0;
  uint64_t failures = 0;
  uint64_t wait_us = 0;
  uint64_t work_us = 0;
  uint64_t max_wait_us = 0;
  uint64_t max_elapsed_us = 0;
  uint64_t over_1ms = 0;
  uint64_t over_16ms = 0;
};

// One update per request, after releasing the file lock. The reporter consumes
// a coherent interval, even when several guest threads complete concurrently.
class Window {
 public:
  void Record(const Request& request, uint32_t length, bool success, uint64_t start_us,
              uint64_t end_us) {
    const uint64_t wait = request.locked_us - start_us;
    const uint64_t elapsed = end_us - start_us;
    std::lock_guard lock(mutex_);
    ++totals_.calls;
    totals_.requested += length;
    totals_.transferred += request.transferred;
    totals_.segments += request.segments;
    totals_.full_pages += request.full_pages;
    totals_.adjacent_pairs += request.adjacent_pairs;
    totals_.longest_run = std::max(totals_.longest_run, request.longest_run);
    totals_.short_reads += request.short_reads;
    totals_.failures += !success;
    totals_.wait_us += wait;
    totals_.work_us += elapsed - wait;
    totals_.max_wait_us = std::max(totals_.max_wait_us, wait);
    totals_.max_elapsed_us = std::max(totals_.max_elapsed_us, elapsed);
    totals_.over_1ms += elapsed >= 1000;
    totals_.over_16ms += elapsed >= 16000;
  }

  Totals Take() {
    std::lock_guard lock(mutex_);
    return std::exchange(totals_, Totals{});
  }

 private:
  std::mutex mutex_;
  Totals totals_;
};

inline Window& Current() {
  static Window window;
  return window;
}

}  // namespace rex::system::scatter_profile
