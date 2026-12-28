#include <catch2/catch_test_macros.hpp>

#include <memory>

#include "system/file_position.h"
#include "system/wait_storage.h"

using namespace rex::system;

TEST_CASE("Wait references survive dispatch, preserve order and unwind on failure", "[system]") {
  using WaitSet = wait_detail::WaitObjects<int, std::shared_ptr<int>>;
  for (uint32_t count : {1u, 2u, 8u, 9u, wait_detail::kMaxWaitObjects}) {
    for (uint32_t stop = 0; stop <= count; ++stop) {
      std::weak_ptr<int> first;
      {
        WaitSet set(count);
        CHECK(set.refs.is_inline() == (count <= 8));
        CHECK(set.objects.size() == wait_detail::kMaxWaitObjects);
        uint32_t calls = 0;
        bool success = set.Resolve([&](uint32_t index) -> std::shared_ptr<int> {
          ++calls;
          if (index == stop) return nullptr;
          auto ref = std::make_shared<int>(index);
          if (!index) first = ref;
          return ref;
        });
        CHECK(success == (stop == count));
        CHECK(calls == std::min(count, stop + 1));
        CHECK(first.expired() == (stop == 0));
        for (uint32_t i = 0; i < stop; ++i) {
          REQUIRE(set.objects[i] == set.refs[i].get());
          CHECK(*set.objects[i] == int(i));
        }
      }
      CHECK(first.expired());
    }
  }
}

TEST_CASE("Guest wait deadlines stay finite across 100 ns conversion", "[system]") {
  using namespace wait_detail;
  constexpr uint64_t now = 133000000000000000ull;
  CHECK(TimeoutMillis(0, now) == 0);
  CHECK(TimeoutMillis(-9999, now) == 0);
  CHECK(TimeoutMillis(-20001, now) == 2);
  CHECK(TimeoutMillis(INT64_MIN, now) == UINT32_MAX - 1);
  CHECK(TimeoutMillis(now - 1, now) == 0);
  CHECK(TimeoutMillis(now, now) == 0);
  CHECK(TimeoutMillis(now + 1, now) == 1);
  CHECK(TimeoutMillis(now + 10000, now) == 1);
  CHECK(TimeoutMillis(now + 10001, now) == 2);
  CHECK(TimeoutMillis(INT64_MAX, now) == UINT32_MAX - 1);
  CHECK(FiniteMillis(UINT32_MAX) == UINT32_MAX - 1);
}

TEST_CASE("Scatter offsets distinguish explicit rewind from sequential IO", "[system][scatter]") {
  using namespace file_detail;
  for (uint64_t start : std::array<uint64_t, 4>{0, 83, 1ull << 34, UINT64_MAX}) {
    uint64_t cursor = 49152;
    const auto base = start == UINT64_MAX ? cursor : start;
    uint32_t transferred = 0;
    for (auto bytes : {4096u, 4096u, 201u}) {
      auto offset = ResolveOffset(SegmentOffset(start, transferred), cursor);
      CHECK(offset == base + transferred);
      cursor = offset + bytes;
      transferred += bytes;
    }
    CHECK(ResolveOffset(UINT64_MAX, cursor) == base + 8393);
    CHECK(ResolveOffset(0, cursor) == 0);
  }
  CHECK(SegmentOffset(UINT64_MAX - 1, 4096) == UINT64_MAX - 1);
}

TEST_CASE("Invalid and oversized waits are rejected before object lookup", "[system]") {
  using namespace wait_detail;
  for (uint32_t bad : {0u, kMaxWaitObjects + 1, UINT32_MAX}) {
    CHECK_FALSE(ValidWaitSet(bad, 0));
    CHECK_FALSE(ValidWaitSet(bad, 1));
    WaitObjects<int, std::shared_ptr<int>> objects(bad);
    unsigned lookups = 0;
    CHECK_FALSE(objects.Resolve([&](uint32_t) {
      ++lookups;
      return std::shared_ptr<int>{};
    }));
    CHECK(lookups == 0);
    CHECK(objects.refs.is_inline());
  }
  CHECK(ValidWaitSet(1, 0));
  CHECK(ValidWaitSet(kMaxWaitObjects, 1));
  CHECK_FALSE(ValidWaitSet(1, 2));
}

TEST_CASE("A physical read publishes only its completed, substituted bytes", "[system][scatter]") {
  using rex::system::file_detail::PublishRead;
  std::array<uint8_t, 8192> destination{};
  uint32_t rewrites = 0;
  uint32_t invalidations = 0;
  auto rewrite = [&](uint32_t count) {
    ++rewrites;
    std::fill_n(destination.begin(), count, uint8_t{0x5a});
  };
  auto invalidate = [&](uint32_t count) {
    ++invalidations;
    REQUIRE(count == 4096);
    CHECK(destination[0] == 0x5a);
    CHECK(destination[count - 1] == 0x5a);
    CHECK(destination[count] == 0);
  };
  PublishRead(0, true, rewrite, invalidate);
  CHECK(rewrites == 0);
  CHECK(invalidations == 0);
  PublishRead(4096, true, rewrite, invalidate);
  CHECK(rewrites == 1);
  CHECK(invalidations == 1);
  PublishRead(8192, false, rewrite, invalidate);
  CHECK(rewrites == 2);
  CHECK(invalidations == 1);
  CHECK(destination.back() == 0x5a);
}
