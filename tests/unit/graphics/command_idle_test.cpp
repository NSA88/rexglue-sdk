#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <semaphore>
#include <thread>

#include "graphics/command_idle.h"
#include "graphics/n1_command_wake.h"
#include "ui/paint_wake.h"

using namespace std::chrono_literals;
namespace wake = rex::graphics::n1_queue;

TEST_CASE("Only closed, unresolved GPU queries need early idle ticks", "[graphics][sync]") {
  rex::graphics::command_idle::CompletionPoll poll;
  CHECK(poll.NextMillis() == 5);
  poll.pending = true;
  for (auto expected : {1u, 1u, 2u, 5u, 5u, 5u})
    CHECK(poll.NextMillis() == expected);
  poll.pending = false;
  CHECK(poll.NextMillis() == 5);
  poll = {};
  poll.pending = true;
  CHECK(poll.NextMillis() == 1);
}

TEST_CASE("A publication during a completion check cannot strand the ring", "[graphics][sync]") {
  wake::Slot slot{wake::kActive};
  for (bool measure : {false, true}) {
    bool slept = false;
    CHECK_FALSE(wake::ClaimWake(slot, measure));
    auto result = wake::WaitIfEmpty(slot, measure, [] { return false; }, [&] { slept = true; });
    CHECK_FALSE(result.waited);
    CHECK_FALSE(slept);
    CHECK(slot.load() == wake::kActive);
    result = wake::WaitIfEmpty(slot, measure, [] { return true; }, [&] {
      CHECK(wake::ClaimWake(slot, measure));
      CHECK_FALSE(wake::ClaimWake(slot, measure));
    });
    CHECK(result.waited);
    CHECK(slot.load() == wake::kActive);
  }
}

TEST_CASE("New guest work wakes an already sleeping UI without another vblank", "[ui][sync]") {
  std::mutex mutex;
  std::condition_variable signal;
  bool requested = false;
  std::promise<void> armed;
  auto started = armed.get_future();
  bool woke = false;
  std::thread ui([&] {
    std::unique_lock lock(mutex);
    armed.set_value();
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!requested && signal.wait_until(lock, deadline) != std::cv_status::timeout) {
      if (requested) woke = true;
    }
    requested = false;
  });
  started.wait();
  rex::ui::paint_detail::RequestTick(mutex, signal, requested);
  ui.join();
  CHECK(woke);
  CHECK_FALSE(requested);
  rex::ui::paint_detail::RequestTick(mutex, signal, requested);
  rex::ui::paint_detail::RequestTick(mutex, signal, requested);
  CHECK(requested);
}

TEST_CASE("Only consecutive empty Vulkan timeouts extend the sleep", "[graphics][sync]") {
  rex::graphics::command_idle::CompletionPoll poll;
  poll.WaitFinished(true);
  CHECK(poll.NextMillis(true) == 5);
  poll.can_back_off = true;
  for (auto expected : {5u, 10u, 20u, 40u, 40u}) {
    CHECK(poll.NextMillis(true) == expected);
    CHECK(poll.NextMillis(false) == 5);
    poll.WaitFinished(true);
  }
  poll.WaitFinished(false);
  CHECK(poll.NextMillis(true) == 5);
  poll.WaitFinished(true);
  poll.pending = true;
  for (auto expected : {1u, 1u, 2u, 5u, 5u}) {
    CHECK(poll.NextMillis(true) == expected);
    poll.WaitFinished(true);
  }
  poll.pending = false;
  CHECK(poll.NextMillis(true) == 5);
}

TEST_CASE("Ring publication races the consumer arm without relying on a timeout", "[graphics][sync]") {
  // A stale event is legal. The post-arm pointer check must cover it.
  wake::Slot slot{wake::kActive};
  std::atomic<uint32_t> published{0};
  std::counting_semaphore<> event(0);
  std::counting_semaphore<> consumed(0);
  std::atomic<bool> stop{false};
  constexpr uint32_t count = 2048;
  std::thread producer([&] {
    for (uint32_t i = 1; i <= count; ++i) {
      consumed.acquire();
      if (stop.load()) break;
      published.store(i);
      if (wake::ClaimWake(slot, (i & 1) != 0)) event.release();
    }
  });
  uint32_t completed = 0;
  bool timed_out = false;
  while (completed < count && !timed_out) {
    consumed.release();
    while (published.load() == completed && !timed_out) {
      wake::WaitIfEmpty(slot, ((completed + 1) & 1) != 0,
                        [&] { return published.load() == completed; },
                        [&] { timed_out = !event.try_acquire_for(2s); });
    }
    completed = published.load();
  }
  stop.store(true);
  if (timed_out) consumed.release();
  producer.join();
  CHECK_FALSE(timed_out);
  CHECK(completed == count);
  CHECK(slot.load() == wake::kActive);
}
