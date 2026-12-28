/**
 * @file        tests/unit/graphics/vulkan_surface_test.cpp
 * @brief       Vulkan surface negotiation tests without a window or Vulkan device.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <array>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ui/vulkan/vulkan_surface.h"

namespace wsi = rex::ui::vulkan::wsi;

namespace {

constexpr VkFormat kPrimary = VK_FORMAT_B8G8R8A8_UNORM;
constexpr VkFormat kSecondary = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kOther = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
constexpr VkColorSpaceKHR kSrgb = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
constexpr VkColorSpaceKHR kP3 = VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT;

}  // namespace

TEST_CASE("Vulkan honors a single surface format and color space", "[graphics][vulkan_surface]") {
  for (const auto format : {kSecondary, kOther, VK_FORMAT_UNDEFINED}) {
    const std::array formats{VkSurfaceFormatKHR{format, kP3}};
    const auto selected = wsi::SelectSurfaceFormat(formats, kPrimary, kSecondary);
    REQUIRE(selected.has_value());
    CHECK(selected->format == (format == VK_FORMAT_UNDEFINED ? kPrimary : format));
    CHECK(selected->colorSpace == kP3);
  }
  CHECK_FALSE(wsi::SelectSurfaceFormat({}, kPrimary, kSecondary).has_value());
}

TEST_CASE("Vulkan ranks only advertised surface pairs", "[graphics][vulkan_surface]") {
  // Start with non-8888, non-sRGB. Each new pair should improve the selection.
  std::vector<VkSurfaceFormatKHR> formats{{VK_FORMAT_UNDEFINED, kSrgb}};
  for (auto next : {VkSurfaceFormatKHR{kOther, kP3}, VkSurfaceFormatKHR{kOther, kSrgb},
                    VkSurfaceFormatKHR{kSecondary, kP3}, VkSurfaceFormatKHR{kPrimary, kP3},
                    VkSurfaceFormatKHR{kSecondary, kSrgb}, VkSurfaceFormatKHR{kPrimary, kSrgb}}) {
    formats.push_back(next);
    const auto selected = wsi::SelectSurfaceFormat(formats, kPrimary, kSecondary);
    REQUIRE(selected.has_value());
    CHECK(selected->format == next.format);
    CHECK(selected->colorSpace == next.colorSpace);
  }
  const auto android = wsi::SelectSurfaceFormat(formats, kSecondary, kPrimary);
  REQUIRE(android.has_value());
  CHECK(android->format == kSecondary);
}

TEST_CASE("Vulkan recounts a growing list after VK_INCOMPLETE", "[graphics][vulkan_surface]") {
  std::vector<uint32_t> values;
  unsigned counts = 0;
  unsigned fills = 0;
  const auto result = wsi::Enumerate(values, [&](uint32_t* count, uint32_t* data) {
    if (!data) {
      *count = ++counts == 1 ? 2 : 3;
      return VK_SUCCESS;
    }
    REQUIRE(++fills <= 2);
    for (uint32_t i = 0; i < *count; ++i) {
      data[i] = i;
    }
    // When the list grows, the number written is still the old capacity.
    return *count == 2 ? VK_INCOMPLETE : VK_SUCCESS;
  });
  CHECK(result == VK_SUCCESS);
  CHECK(counts == 2);
  CHECK(fills == 2);
  CHECK(values == std::vector<uint32_t>{0, 1, 2});
}

TEST_CASE("Vulkan trims shrinking and empty lists", "[graphics][vulkan_surface]") {
  std::vector<uint32_t> values{42};
  const auto result = wsi::Enumerate(values, [](uint32_t* count, uint32_t* data) {
    if (data) {
      data[0] = 7;
      *count = 1;
    } else {
      *count = 3;
    }
    return VK_SUCCESS;
  });
  CHECK(result == VK_SUCCESS);
  CHECK(values == std::vector<uint32_t>{7});

  const auto empty = wsi::Enumerate(values, [](uint32_t* count, uint32_t* data) {
    REQUIRE(data == nullptr);
    *count = 0;
    return VK_SUCCESS;
  });
  CHECK(empty == VK_SUCCESS);
  CHECK(values.empty());
}

TEST_CASE("Vulkan enumeration discards partial results on failure", "[graphics][vulkan_surface]") {
  for (bool fail_on_count : {true, false}) {
    std::vector<uint32_t> values{42};
    const auto result = wsi::Enumerate(values, [&](uint32_t* count, uint32_t* data) {
      *count = 1;
      return fail_on_count || data ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
    });
    CHECK(result == VK_ERROR_SURFACE_LOST_KHR);
    CHECK(values.empty());
  }
}

TEST_CASE("Vulkan bounds retries for an unstable surface", "[graphics][vulkan_surface]") {
  std::vector<uint32_t> values;
  unsigned calls = 0;
  const auto result = wsi::Enumerate(values, [&](uint32_t* count, uint32_t* data) {
    REQUIRE(++calls <= 8);
    *count = 1;
    return data ? VK_INCOMPLETE : VK_SUCCESS;
  });
  CHECK(result == VK_INCOMPLETE);
  CHECK(values.empty());
}

TEST_CASE("Vulkan keeps suboptimal acquisition and present errors", "[graphics][vulkan_surface]") {
  CHECK(wsi::PresentationResult(VK_SUCCESS, VK_SUCCESS) == VK_SUCCESS);
  CHECK(wsi::PresentationResult(VK_SUCCESS, VK_SUBOPTIMAL_KHR) == VK_SUBOPTIMAL_KHR);
  CHECK(wsi::PresentationResult(VK_SUBOPTIMAL_KHR, VK_SUCCESS) == VK_SUBOPTIMAL_KHR);
  for (const auto error : {VK_ERROR_DEVICE_LOST, VK_ERROR_OUT_OF_DATE_KHR,
                           VK_ERROR_SURFACE_LOST_KHR}) {
    CHECK(wsi::PresentationResult(VK_SUBOPTIMAL_KHR, error) == error);
  }
}

TEST_CASE("Vulkan UI acquire retries are bounded until a usable image", "[vulkan]") {
  bool requested = false;
  CHECK_FALSE(wsi::RetryUIAcquire(VK_TIMEOUT, false, requested));
  CHECK_FALSE(wsi::RetryUIAcquire(VK_ERROR_OUT_OF_DATE_KHR, true, requested));
  CHECK(wsi::RetryUIAcquire(VK_NOT_READY, true, requested));
  CHECK_FALSE(wsi::RetryUIAcquire(VK_TIMEOUT, true, requested));
  CHECK_FALSE(wsi::RetryUIAcquire(VK_SUCCESS, false, requested));
  CHECK(wsi::RetryUIAcquire(VK_TIMEOUT, true, requested));
  CHECK_FALSE(wsi::RetryUIAcquire(VK_SUBOPTIMAL_KHR, true, requested));
  CHECK(wsi::RetryUIAcquire(VK_NOT_READY, true, requested));
}
