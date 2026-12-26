/**
 * @file        tests/unit/graphics/shared_memory_upload_ranges_test.cpp
 * @brief       Unit tests for the upload page runs of SharedMemory::RequestRanges
 *              (src/graphics/shared_memory_upload_ranges.h)
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <cstdint>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "graphics/shared_memory_upload_ranges.h"

using rex::graphics::AppendUploadPageRange;

namespace {

using Runs = std::vector<std::pair<uint32_t, uint32_t>>;

}  // namespace

TEST_CASE("AppendUploadPageRange starts and separates runs", "[graphics][shared_memory]") {
  Runs runs;

  SECTION("adds the first run") {
    AppendUploadPageRange(runs, 10, 3);
    CHECK(runs == Runs{{10, 3}});
  }

  SECTION("ignores an empty run") {
    AppendUploadPageRange(runs, 10, 0);
    CHECK(runs.empty());
  }

  SECTION("keeps a run after a gap separate") {
    AppendUploadPageRange(runs, 10, 3);
    AppendUploadPageRange(runs, 14, 2);
    CHECK(runs == Runs{{10, 3}, {14, 2}});
  }
}

TEST_CASE("AppendUploadPageRange joins runs that touch or share pages",
          "[graphics][shared_memory]") {
  Runs runs;
  AppendUploadPageRange(runs, 10, 3);  // Pages 10, 11, 12.

  SECTION("joins a run that starts right after the last one") {
    AppendUploadPageRange(runs, 13, 2);
    CHECK(runs == Runs{{10, 5}});
  }

  SECTION("joins a run that starts in the last page of the previous one") {
    // Two byte ranges that end and start in page 12.
    AppendUploadPageRange(runs, 12, 4);
    CHECK(runs == Runs{{10, 6}});
  }

  SECTION("keeps the longer end when the new run lies inside the last one") {
    AppendUploadPageRange(runs, 11, 1);
    CHECK(runs == Runs{{10, 3}});
  }

  SECTION("joins a run that starts at the same page") {
    AppendUploadPageRange(runs, 10, 5);
    CHECK(runs == Runs{{10, 5}});
  }

  SECTION("only looks at the last run") {
    AppendUploadPageRange(runs, 20, 2);
    AppendUploadPageRange(runs, 21, 3);
    CHECK(runs == Runs{{10, 3}, {20, 4}});
  }
}

TEST_CASE("AppendUploadPageRange gives runs with no page twice", "[graphics][shared_memory]") {
  // Pages of four byte ranges sorted by start, as RequestRanges produces them:
  // the second and third share page 7, the third and fourth page 9.
  Runs runs;
  AppendUploadPageRange(runs, 1, 2);
  AppendUploadPageRange(runs, 5, 3);
  AppendUploadPageRange(runs, 7, 3);
  AppendUploadPageRange(runs, 9, 1);

  REQUIRE(runs == Runs{{1, 2}, {5, 5}});
  for (size_t i = 1; i < runs.size(); ++i) {
    CHECK(runs[i - 1].first + runs[i - 1].second < runs[i].first);
  }
}

TEST_CASE("A guest rewrite between fingerprinting and staging cannot hide a later upload",
          "[shared_memory]") {
  using rex::graphics::ValidateStagedPageHashes;
  // A CPU write invalidates the page before B reaches the staging buffer.
  // Guest data goes back to A before the next request.
  constexpr uint64_t a = 0x1234, b = 0x5678;
  uint64_t cached = a, staged = b;
  bool valid = false;
  auto request_a = [&] {
    if (cached != a) {
      staged = a;
      cached = a;
    }
  };
  request_a();
  REQUIRE(staged == b);  // Reproduce the stale copy without validation.
  ValidateStagedPageHashes(0, 1, [&](uint32_t, uint32_t) { return valid; },
                           [&](uint32_t) -> uint64_t& { return cached; });
  REQUIRE(cached == 0);
  valid = true;
  request_a();
  REQUIRE(staged == a);
  REQUIRE(cached == a);
}

TEST_CASE("Split uploads discard only invalidated fingerprints", "[shared_memory]") {
  using rex::graphics::ValidateStagedPageHashes;
  std::vector<uint64_t> hashes(192);
  for (uint32_t missing = 0; missing < hashes.size(); ++missing) {
    std::fill(hashes.begin(), hashes.end(), 7);
    auto resident = [missing](uint32_t first, uint32_t count) {
      return missing < first || missing >= first + count;
    };
    auto hash_at = [&](uint32_t page) -> uint64_t& { return hashes.at(page); };
    ValidateStagedPageHashes(0, 0, resident, hash_at);
    ValidateStagedPageHashes(61, 4, resident, hash_at);
    ValidateStagedPageHashes(65, 65, resident, hash_at);
    const bool in_run = missing >= 61 && missing < 130;
    CHECK(hashes[missing] == (in_run ? 0 : 7));
    CHECK(std::count(hashes.begin(), hashes.end(), uint64_t{0}) == (in_run ? 1 : 0));
  }
}
