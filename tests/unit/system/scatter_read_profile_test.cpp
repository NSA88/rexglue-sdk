// Scatter diagnostics use synthetic addresses and clock samples only.
#include <catch2/catch_test_macros.hpp>

#include <thread>
#include <vector>

#include "system/scatter_read_profile.h"

using rex::system::scatter_profile::Request;
using rex::system::scatter_profile::Window;

namespace {
constexpr uint32_t kPage = 4096;

void Full(Request& request, uint32_t address) {
  request.Segment(address, kPage, kPage, kPage, true);
}
}  // namespace

TEST_CASE("Scatter counts full, aligned guest runs within a request", "[system][scatter]") {
  Request request;
  Full(request, 0x1000);
  Full(request, 0x2000);
  Full(request, 0x3000);
  Full(request, 0x8000);
  Full(request, 0x9000);
  request.Segment(0xA000, 321, 321, kPage, true);
  CHECK(request.transferred == 5 * kPage + 321);
  CHECK(request.segments == 6);
  CHECK(request.full_pages == 5);
  CHECK(request.longest_run == 3);
  CHECK(request.adjacent_pairs == 3);
  CHECK(request.short_reads == 0);
}

TEST_CASE("Scatter adjacency rejects wraparound and unaligned destinations", "[system][scatter]") {
  Request request;
  Full(request, 0xFFFFF000u);
  Full(request, 0);
  Full(request, 1);
  Full(request, 4097);
  Full(request, 0x1000);
  Full(request, 0x1000);
  CHECK(request.full_pages == 4);
  CHECK(request.longest_run == 1);
  CHECK(request.adjacent_pairs == 0);
}

TEST_CASE("Scatter counts only successful bytes and separates errors from short reads",
          "[system][scatter]") {
  Request request;
  Full(request, 0x1000);
  request.Segment(0x2000, kPage, 77, kPage, true);
  Full(request, 0x3000);
  request.Segment(0x4000, kPage, 10, kPage, false);
  request.locked_us = 1040;
  Window window;
  window.Record(request, 5 * kPage, false, 40, 16040);
  auto totals = window.Take();
  CHECK(totals.requested == 5 * kPage);
  CHECK(totals.transferred == 2 * kPage + 77);
  CHECK(totals.segments == 4);
  CHECK(totals.full_pages == 2);
  CHECK(totals.adjacent_pairs == 0);
  CHECK(totals.short_reads == 1);
  CHECK(totals.failures == 1);
  CHECK(totals.wait_us == 1000);
  CHECK(totals.work_us == 15000);
  CHECK(totals.max_elapsed_us == 16000);
  CHECK(totals.over_1ms == 1);
  CHECK(totals.over_16ms == 1);
  CHECK(window.Take().calls == 0);
}

TEST_CASE("Scatter intervals include empty requests without inventing pages", "[system][scatter]") {
  Window window;
  Request empty;
  empty.locked_us = 42;
  window.Record(empty, 0, true, 42, 42);
  auto totals = window.Take();
  CHECK(totals.calls == 1);
  CHECK(totals.segments == 0);
  CHECK(totals.longest_run == 0);
  CHECK(totals.failures == 0);
  CHECK(totals.max_elapsed_us == 0);
}

TEST_CASE("Scatter durations classify exact thresholds and keep request boundaries",
          "[system][scatter]") {
  Window window;
  uint32_t addr = 0x1000;
  for (uint64_t duration : {999, 1000, 15999, 16000}) {
    Request request;
    Full(request, addr);
    addr += kPage;
    request.locked_us = duration / 2;
    window.Record(request, kPage, true, 0, duration);
  }
  const auto totals = window.Take();
  CHECK(totals.calls == 4);
  CHECK(totals.longest_run == 1);
  CHECK(totals.adjacent_pairs == 0);
  CHECK(totals.max_wait_us == 8000);
  CHECK(totals.over_1ms == 3);
  CHECK(totals.over_16ms == 1);
  CHECK(totals.wait_us + totals.work_us == 33998);
}

TEST_CASE("Scatter accounting handles concurrent readers and drains", "[system][scatter]") {
  Window window;
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([&] {
      Request request;
      Full(request, 0x1000);
      Full(request, 0x2000);
      request.locked_us = 6;
      for (int j = 0; j < 2000; ++j) {
        window.Record(request, 2 * kPage, true, 5, 9);
      }
    });
  }
  uint64_t count = 0;
  auto drain = [&] {
    const auto totals = window.Take();
    count += totals.calls;
    CHECK(totals.wait_us == totals.calls);
    CHECK(totals.work_us == 3 * totals.calls);
    CHECK(totals.transferred == totals.calls * 2 * kPage);
    CHECK(totals.adjacent_pairs == totals.calls);
  };
  drain();
  for (auto& thread : threads) {
    thread.join();
  }
  drain();
  CHECK(count == 8000);
}
