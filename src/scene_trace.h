#pragma once

#if defined(_WIN32) && defined(REX_LOCAL_FRAME_TRACE)
#include "frame_sync_trace.h"

namespace rex::scene_trace {

// Runtime counters. Writes may be concurrent across the 3D and streaming
// threads. Attribute time on completion, never perform I/O in a fault handler.
struct alignas(64) Total {
  std::atomic<uint64_t> count{0}, us{0}, bytes{0};
};

inline Total watches, reads, scatters;
inline std::atomic<uint64_t> process_lookups{0};

struct Scope {
  Total& total;
  uint64_t start = sync_trace::Now();
  ~Scope() {
    total.us.fetch_add(sync_trace::Now() - start, std::memory_order_relaxed);
    total.count.fetch_add(1, std::memory_order_relaxed);
  }
};

inline void Snapshot(uint64_t timestamp) {
  static sync_trace::Stream output(L".scene");
  auto take = [](auto& value) { return value.exchange(0, std::memory_order_relaxed); };
  output.Write({timestamp, take(watches.count), take(watches.us), take(reads.count),
                take(reads.us), take(reads.bytes), take(scatters.count), take(scatters.us),
                take(scatters.bytes), take(process_lookups)});
}

// Only the GPU plugin writes this stream. Compare successive publications
// on the same host thread. Capture cycle counts, not a guessed CPU frequency.
// Do not delay another producer when the diagnostic slot is occupied.
inline void Published(uint32_t index) {
  static sync_trace::Stream output(L".producer");
  static std::atomic_flag writing = ATOMIC_FLAG_INIT;
  static std::atomic<uint64_t> dropped{0};
  struct State {
    uint64_t time = 0, cycles = 0, writes = 0;
    uint32_t previous = 0;
  };
  static thread_local State state;
  const auto now = sync_trace::Now();
  ULONG64 cycles = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cycles);
  ++state.writes;
  if (state.time && now - state.time >= 3000) {
    if (!writing.test_and_set(std::memory_order_acquire)) {
      output.Write({sync_trace::Now(), GetCurrentThreadId(), state.time, now,
                    state.cycles && cycles >= state.cycles ? cycles - state.cycles : 0,
                    state.writes, state.previous, index, dropped.load(std::memory_order_relaxed), 0});
      writing.clear(std::memory_order_release);
    } else {
      dropped.fetch_add(1, std::memory_order_relaxed);
    }
  }
  state.time = now;
  state.cycles = cycles;
  state.previous = index;
}

}  // namespace rex::scene_trace
#endif
