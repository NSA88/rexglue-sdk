#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <vector>

#include "graphics/command_stream.h"

namespace stream_test {
namespace cs = rex::graphics::command_stream;
constexpr auto Guest(uint32_t x) {
  if constexpr (std::endian::native == std::endian::little) return std::byteswap(x);
  return x;
}

TEST_CASE("Indirect commands retain padding, register payloads and special boundaries",
          "[graphics][commands]") {
  for (const uint32_t length : {1u, 2u, 6u, 16u, 64u, 1024u, 16384u}) {
    for (uint32_t pad = 0; pad <= 4; ++pad) {
      std::vector<uint32_t> stream(pad, Guest(0x80000000));
      if (pad == 4) stream[0] = 0;
      stream.push_back(Guest(((length - 1) << 16) | 0x4000));
      // Packet-shaped payload words must never be treated as headers.
      stream.insert(stream.end(), length, Guest(0x80000000));
      const auto* start = reinterpret_cast<const uint8_t*>(stream.data());
      const auto p = cs::ReadPrefix(start, static_cast<uint32_t>(stream.size()));
      REQUIRE(p.headers == pad + 1);
      CHECK(p.first == 0x4000);
      CHECK(p.words == length);
      const auto incomplete = cs::ReadPrefix(start, pad + length);
      CHECK(incomplete.headers == pad);
      CHECK(incomplete.words == 0);
    }
  }
  for (uint32_t special : {0x40000000u, 0xC0000001u, 0xCDCDCDCDu, 0x00008003u, 0xC0013F00u}) {
    const uint32_t words[] = {0, Guest(0xBFFFFFFF), Guest(special), 0, 0};
    const auto p = cs::ReadPrefix(reinterpret_cast<const uint8_t*>(words), 5);
    REQUIRE(p.headers == 2);
    CHECK(p.words == 0);
  }
  CHECK(cs::ReadPrefix(nullptr, 0).headers == 0);
  const uint32_t padding[] = {Guest(0x80000000), 0};
  CHECK(cs::ReadPrefix(reinterpret_cast<const uint8_t*>(padding), 2).headers == 2);
}

TEST_CASE("Six-word fetches retain exact changed pairs at every alignment", "[graphics][commands]") {
  for (uint32_t pad = 0; pad < 4; ++pad) {
    for (uint32_t mask = 0; mask <= 63; ++mask) {
      alignas(16) std::array<uint32_t, 12> storage{}, input{}, expected{};
      storage.fill(0xA5775432u);
      expected = storage;
      auto* dest = storage.data() + pad + 1;
      auto* source = input.data() + 3 - pad;
      for (uint32_t i = 0; i < 6; ++i) {
        uint32_t value = (mask & (1u << i)) ? i * 0x213579BDu : dest[i];
        source[i] = Guest(value);
        expected[pad + 1 + i] = value;
      }
      REQUIRE(cs::UpdateSix(dest, source) == mask);
      REQUIRE(storage == expected);
      REQUIRE(cs::UpdateSix(dest, source) == 0);
    }
  }
}

TEST_CASE("Vulkan state writes preserve byte order and exclude side effects", "[graphics][commands]") {
  for (const uint32_t start : {0u, 0x578u, 0xA31u, 0x1922u, 0x1FFFu, 0x2400u, 0x4000u,
                               0x4800u, 0xFFFFFFFFu}) {
    CHECK_FALSE(cs::IsPlainState(start, 1));
  }
  CHECK_FALSE(cs::IsPlainState(0x2000, 0));
  CHECK_FALSE(cs::IsPlainState(0x23FF, 2));
  CHECK_FALSE(cs::IsPlainState(0x2000, UINT32_MAX));
  std::array<uint32_t, 1024> input{}, output{};
  for (uint32_t i = 0; i < 1024; ++i) input[i] = Guest(0x807F0000u + i);
  REQUIRE(cs::IsPlainState(0x2000, 1024));
  cs::WriteState(output.data(), input.data(), 1024);
  for (uint32_t i = 0; i < 1024; ++i) REQUIRE(output[i] == 0x807F0000u + i);
}
}  // namespace stream_test
