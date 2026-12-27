#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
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
