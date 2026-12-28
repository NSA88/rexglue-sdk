/**
 * @file        src/ui/vulkan/vulkan_surface.h
 * @brief       Vulkan swapchain enumeration and surface format selection.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace rex::ui::vulkan::wsi {

// An overlay may be the only paint producer. A timed-out acquire runs no
// drawers, so arrange one retry, never a self-sustaining paint loop.
inline bool RetryUIAcquire(VkResult result, bool draw_ui, bool& requested) {
  if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) requested = false;
  if (!draw_ui || requested || (result != VK_TIMEOUT && result != VK_NOT_READY))
    return false;
  requested = true;
  return true;
}

// VK_INCOMPLETE reports how many entries were written, not the new capacity
// required. Requery the count, but don't block the UI indefinitely if the
// surface keeps changing. Never expose a partially populated list.
template <typename T, typename Query>
VkResult Enumerate(std::vector<T>& values, Query query) {
  constexpr unsigned kMaxAttempts = 4;
  values.clear();
  for (unsigned attempt = 0; attempt < kMaxAttempts; ++attempt) {
    uint32_t count = 0;
    VkResult result = query(&count, nullptr);
    if (result == VK_INCOMPLETE) {
      continue;
    }
    if (result != VK_SUCCESS || !count) {
      return result;
    }

    values.resize(count);
    result = query(&count, values.data());
    if (result == VK_SUCCESS) {
      values.resize(count);
      return VK_SUCCESS;
    }
    values.clear();
    if (result != VK_INCOMPLETE) {
      return result;
    }
  }
  return VK_INCOMPLETE;
}

inline std::optional<VkSurfaceFormatKHR> SelectSurfaceFormat(
    std::span<const VkSurfaceFormatKHR> formats, VkFormat primary, VkFormat secondary) {
  // A single UNDEFINED entry permits any image format, but the advertised
  // color space still applies.
  if (formats.size() == 1 && formats.front().format == VK_FORMAT_UNDEFINED) {
    return VkSurfaceFormatKHR{primary, formats.front().colorSpace};
  }

  // Prefer 8888, then sRGB within each group. Keep the driver's order for ties.
  std::optional<VkSurfaceFormatKHR> best;
  int best_rank = 6;
  for (const auto& candidate : formats) {
    if (candidate.format == VK_FORMAT_UNDEFINED) {
      continue;
    }
    const bool srgb = candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    int rank;
    if (candidate.format == primary) {
      rank = srgb ? 0 : 2;
    } else if (candidate.format == secondary) {
      rank = srgb ? 1 : 3;
    } else {
      rank = srgb ? 4 : 5;
    }
    if (rank < best_rank) {
      best = candidate;
      best_rank = rank;
    }
  }
  return best;
}

// An acquired suboptimal image is still presented. Preserve the hint for the
// presenter's existing reconnect policy, without hiding a presentation error.
constexpr VkResult PresentationResult(VkResult acquire, VkResult present) {
  return present == VK_SUCCESS && acquire == VK_SUBOPTIMAL_KHR ? VK_SUBOPTIMAL_KHR : present;
}

}  // namespace rex::ui::vulkan::wsi
