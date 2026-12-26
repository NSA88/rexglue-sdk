/**
 * @file        src/graphics/shared_memory_upload_ranges.h
 * @brief       Builds the list of page runs SharedMemory::RequestRanges uploads
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * Adapted from NSA88's Fable II Vulkan work (himdo/Fable-2-Recomp#301).
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

namespace rex::graphics {

// Adds the page run [page_start, page_start + page_count) to runs, which is
// sorted by start page. page_start must not be below the start of the last run.
//
// RequestRanges merges the requested byte ranges, so they don't overlap, but
// two of them can still share a page: one ends in the middle of a page and the
// next starts later in the same page. Both then find that page invalid (it only
// becomes valid in UploadRanges), and without the join here it would be in two
// runs: copied twice, with overlapping destination regions in one copy command
// (not allowed by vkCmdCopyBuffer). Runs that touch or overlap are joined.
inline void AppendUploadPageRange(std::vector<std::pair<uint32_t, uint32_t>>& runs,
                                  uint32_t page_start, uint32_t page_count) {
  if (!page_count) {
    return;
  }
  if (!runs.empty()) {
    std::pair<uint32_t, uint32_t>& last = runs.back();
    const uint32_t last_end = last.first + last.second;
    if (page_start <= last_end) {
      last.second = std::max(last_end, page_start + page_count) - last.first;
      return;
    }
  }
  runs.emplace_back(page_start, page_count);
}

// Fingerprints are computed from guest pages before staging. A CPU write
// between hashing A and copying B can leave the host copy tagged as A.
// If the guest returns to A, the next upload would incorrectly be skipped.
// Recheck the protection bits after the copy and retire only suspect hashes.
// Never read the upload mapping back (it may be write-combined).
template <typename Resident, typename HashAt>
inline void ValidateStagedPageHashes(uint32_t first, uint32_t count, Resident resident,
                                     HashAt hash_at) {
  // Keep the staging reads ahead of the optimistic validity check.
  std::atomic_thread_fence(std::memory_order_acq_rel);
  if (!count || resident(first, count)) return;
  for (uint32_t page = first; page < first + count; ++page) {
    if (count == 1 || !resident(page, 1)) hash_at(page) = 0;
  }
}

}  // namespace rex::graphics
