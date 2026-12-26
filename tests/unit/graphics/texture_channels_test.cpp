#include <array>
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include <rex/graphics/xenos.h>

#include "graphics/pipeline/texture/swizzle.h"

namespace {
using rex::graphics::texture::ComposeSwizzle;
namespace xenos = rex::graphics::xenos;

// Reference the selector rules directly. Check all 12-bit guest masks,
// including constants and reserved aliases, with all possible format maps.
constexpr uint32_t ReferenceSwizzle(uint32_t guest, uint32_t format) {
  uint32_t expected = 0;
  for (uint32_t lane = 0; lane < 4; ++lane) {
    const uint32_t selector = (guest >> (3 * lane)) & 7;
    const uint32_t component = selector >= 4 ? (selector & 5) : ((format >> (3 * selector)) & 7);
    expected |= component << (3 * lane);
  }
  return expected;
}
}  // namespace

TEST_CASE("Texture fetches repeat the channels present in the format", "[texture_channels]") {
  using namespace rex::graphics::xenos;
  CHECK(ComposeSwizzle(XE_GPU_TEXTURE_SWIZZLE_RGBA, XE_GPU_TEXTURE_SWIZZLE_RGRG) ==
        XE_GPU_MAKE_TEXTURE_SWIZZLE(R, G, R, G));
  CHECK(ComposeSwizzle(XE_GPU_TEXTURE_SWIZZLE_RGBA, XE_GPU_TEXTURE_SWIZZLE_RGBR) ==
        XE_GPU_MAKE_TEXTURE_SWIZZLE(R, G, B, R));
  CHECK(ComposeSwizzle(XE_GPU_MAKE_TEXTURE_SWIZZLE(A, B, 0, 1),
                       XE_GPU_TEXTURE_SWIZZLE_RGRG) == XE_GPU_MAKE_TEXTURE_SWIZZLE(G, R, 0, 1));
  CHECK(ComposeSwizzle(XE_GPU_MAKE_TEXTURE_SWIZZLE(A, B, G, R),
                       XE_GPU_MAKE_TEXTURE_SWIZZLE(R, B, G, R)) ==
        XE_GPU_MAKE_TEXTURE_SWIZZLE(R, G, B, R));
}

TEST_CASE("Host selector composition matches all scalar combinations", "[texture_channels]") {
  for (uint32_t guest = 0; guest < 4096; ++guest) {
    for (uint32_t format = 0; format < 4096; ++format) {
      const auto got = ComposeSwizzle(guest, format);
      const auto expected = ReferenceSwizzle(guest, format);
      if (got != expected) {
        CAPTURE(guest, format);
        REQUIRE(got == expected);
      }
    }
  }
  SUCCEED();
}
