#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace rex::thread {

// A hint for long-running guest polls, never a substitute for the guest predicate.
// Use a translated host address so independent guest address spaces stay separate.
// Notify after publishing. Aliases, hash collisions and uninstrumented writers are
// safe: a wake only requests another guest poll and every sleep has a deadline.
class GuestSignal {
  struct Bucket {
    std::mutex lock;
    std::condition_variable changed;
    std::uint64_t generation = 0;
  };

  static Bucket& bucket(const void* key) {
    static Bucket buckets[64];
    auto p = reinterpret_cast<std::uintptr_t>(key);
    return buckets[((p >> 2) ^ (p >> 8) ^ (p >> 16)) & 63];
  }

 public:
  static void Notify(const void* key) {
    auto& b = bucket(key);
    {
      std::lock_guard guard(b.lock);
      ++b.generation;
    }
    b.changed.notify_all();
  }

  enum class Result { ready, notified, timeout };

  template <class Pending>
  static Result WaitWhile(const void* key, std::chrono::microseconds limit, Pending pending) {
    auto& b = bucket(key);
    std::unique_lock guard(b.lock);
    const auto generation = b.generation;
    // Never hold the bucket lock across guest memory accesses or callbacks.
    guard.unlock();
    if (!pending()) return Result::ready;
    guard.lock();
    return b.changed.wait_for(guard, limit, [&] { return generation != b.generation; })
               ? Result::notified
               : Result::timeout;
  }
};

}  // namespace rex::thread
