// Synthetic packet boundaries, guest ring ownership and device publication.
// No game assets or sound device required.
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <thread>
#include <catch2/catch_test_macros.hpp>
#include <rex/audio/conversion.h>
#include <rex/audio/downmix.h>
#include <rex/audio/stereo_boost.h>
#include <rex/audio/xma/transfer.h>

namespace rex::audio {

TEST_CASE("XMA copies the exact bit range even when the header is split", "[audio]") {
  constexpr uint32_t n = 2044;
  std::array<uint8_t, n * 2> bytes{};
  for (uint32_t i = 0; i < bytes.size(); ++i)
    bytes[i] = (i * 73 + 19) ^ (i >> 3);
  const auto bit = [&](uint32_t k) { return (bytes[k / 8] >> (7 - k % 8)) & 1u; };
  for (unsigned left = 0; left < 8; ++left) {
    for (unsigned start : {0u, 57u, n - 4, n - 3, n - 2, n - 1}) {
      for (unsigned length : {15u, 16u, 17u, 31u, 32u, 33u, 511u, 2048u, 16351u, 16352u, 32688u}) {
        const auto offset = start * 8 + left;
        std::array<uint8_t, n * 2 + 1> actual{};
        actual.fill(0xa5);
        const bool ok = xma::CopyFrameBytes(actual.data(), n * 2, bytes.data(), bytes.data() + n, n,
                                            offset, length);
        REQUIRE(ok == (offset + length <= n * 16));
        if (!ok) {
          REQUIRE(actual.front() == 0xa5);
          continue;
        }
        auto expected = actual;
        const auto count = (left + length + 7) / 8;
        std::fill_n(expected.begin(), count, 0);
        for (unsigned k = 0; k < length; ++k) {
          expected[(k + left) / 8] |= bit(offset + k) << (7 - ((k + left) % 8));
        }
        REQUIRE(actual == expected);
        unsigned size = 0;
        for (unsigned k = 0; k < 15; ++k)
          size = size * 2 + bit(offset + k);
        CHECK(xma::FrameLength(actual.data(), left) == size);
      }
    }
  }
  std::array<uint8_t, 8> dst{};
  CHECK_FALSE(xma::CopyFrameBytes(dst.data(), 8, bytes.data(), nullptr, n, n * 8 - 4, 15));
  CHECK_FALSE(xma::CopyFrameBytes(dst.data(), 8, bytes.data(), nullptr, n, 0, 14));
  CHECK_FALSE(xma::CopyFrameBytes(dst.data(), 8, bytes.data(), nullptr, n, 0, 65));
  CHECK_FALSE(xma::CopyFrameBytes(dst.data(), 8, bytes.data(), nullptr, n, 0, 0x7fff));
}

TEST_CASE("XMA drains a loop without overwriting unread blocks or charging twice", "[audio]") {
  for (unsigned total : {4u, 8u}) {
    for (unsigned pending = 1; pending <= total; ++pending) {
      for (unsigned limit = 0; limit <= total; ++limit) {
        for (unsigned free = 0; free <= 10; ++free) {
          for (unsigned request : {0u, 1u, 2u, 4u, 8u, 15u}) {
            const auto part = xma::PlanDrain(total, pending, limit, request, free, 2);
            const auto begin = total - pending;
            const auto end = limit ? limit : total;
            const auto allowed = begin >= end ? 0 : end - begin;
            REQUIRE(part.first == begin);
            REQUIRE(part.count + part.reserved <= free);
            REQUIRE(part.count == std::min({allowed, free, std::max(1u, request)}));
            REQUIRE(part.pending == (part.count == allowed ? 0u : pending - part.count));
            if (part.pending)
              REQUIRE(part.reserved == 0);
            const auto rest = xma::PlanDrain(total, part.pending, limit, 15, 12, 2);
            REQUIRE(part.count + rest.count == allowed);
            REQUIRE(part.reserved + rest.reserved <= 2);
            REQUIRE(rest.pending == 0);
          }
        }
      }
    }
  }
}

TEST_CASE("A decoder update keeps newer guest cursors and refills", "[audio]") {
  struct Context {
    uint32_t loop_count = 3, output_buffer_write_offset = 7, output_buffer_read_offset = 2;
    uint32_t input_buffer_0_valid = 1, input_buffer_1_valid = 0, output_buffer_valid = 1;
    uint32_t input_buffer_read_offset = 32, error_status = 0, current_buffer = 0;
  };
  Context before, guest, decoder;
  guest.output_buffer_read_offset = 6;
  guest.input_buffer_1_valid = 1;
  decoder.input_buffer_0_valid = 0;
  decoder.current_buffer = 1;
  decoder.output_buffer_write_offset = 11;
  decoder.loop_count = 2;
  xma::MergeDecoderFields(guest, before, decoder);
  CHECK(guest.output_buffer_read_offset == 6);
  CHECK(guest.output_buffer_write_offset == 11);
  CHECK(guest.input_buffer_0_valid == 0);
  CHECK(guest.input_buffer_1_valid == 1);
  CHECK(guest.current_buffer == 1);
  CHECK(guest.loop_count == 2);
}

TEST_CASE("Device sees complete mixes across simultaneous control updates", "[audio]") {
  const OutputMix old{GetStereoFold(), GetSurroundMix(), GetOutputGain()};
  const auto make = [](float v) { return OutputMix{{v, v, v, v}, {v, v, v}, v}; };
  SetOutputMix(make(1));
  OutputMix snapshot;
  uint32_t version = 0;
  CHECK(TryReadOutputMix(snapshot, version));
  std::atomic<bool> ready{false};
  std::thread writer([&] {
    while (!ready.load())
      std::this_thread::yield();
    for (unsigned i = 0; i < 20000; ++i)
      SetOutputMix(make(i & 1 ? 0.25f : 0.75f));
  });
  ready = true;
  bool coherent = true;
  for (unsigned i = 0; i < 40000; ++i) {
    TryReadOutputMix(snapshot, version);
    const auto& s = snapshot.stereo;
    const auto& m = snapshot.surround;
    const auto v = snapshot.gain;
    coherent &= s.center == v && s.surround == v && s.lfe == v && s.scale == v && m.center == v &&
                m.surround == v && m.lfe == v;
  }
  writer.join();
  CHECK(coherent);
  CHECK(TryReadOutputMix(snapshot, version));
  CHECK(snapshot.gain == 0.25f);
  SetOutputGain(0.5f);
  CHECK(TryReadOutputMix(snapshot, version));
  CHECK(snapshot.gain == 0.5f);
  CHECK(snapshot.stereo.center == 0.25f);
  SetOutputMix(old);
}

TEST_CASE("Center, rear and front impulses reach the intended device channels", "[audio]") {
  alignas(32) std::array<float, 256 * 6> input{}, surround{}, stereo{};
  for (unsigned c = 0; c < 6; ++c) {
    input.fill(0);
    input[256 * c + 27] = std::bit_cast<float>(std::byteswap(std::bit_cast<uint32_t>(0.5f)));
    conversion::sequential_6_BE_to_interleaved_2_LE(stereo.data(), input.data(), 256, {}, 1);
    conversion::sequential_6_BE_to_interleaved_6_LE(surround.data(), input.data(), 256, {}, 1);
    for (unsigned i = 0; i < 6; ++i)
      CHECK(surround[6 * 27 + i] == (c == i ? 0.5f : 0.0f));
    CHECK((stereo[54] > 0) == (c == 0 || c == 2 || c == 4));
    CHECK((stereo[55] > 0) == (c == 1 || c == 2 || c == 5));
  }
}

TEST_CASE("Stereo boost preserves defaults and raises quiet signals", "[audio]") {
  std::array<float, 6> data{0.25f, -0.125f, 0.0f, 0.0f, -1.0f, 0.9f};
  const auto original = data;
  BoostStereo(data.data(), 3, 100);
  CHECK(data == original);
  BoostStereo(data.data(), 3, 160);
  CHECK(data[0] == 0.4f);
  CHECK(data[1] == -0.2f);
  CHECK(data[2] == 0.0f);
  CHECK(data[3] == 0.0f);
  CHECK(data[4] > -1.0f);
  CHECK(data[4] < -0.9f);
  CHECK(std::abs(data[5] + 0.9f * data[4]) < 0.000001f);
}

TEST_CASE("Stereo peaks stay bounded and ordered with stable balance", "[audio]") {
  float previous = 0;
  for (int i = 1; i <= 1000; ++i) {
    float pair[]{-i / 2000.0f, i / 1000.0f};
    BoostStereo(pair, 1, 200);
    REQUIRE(pair[1] > previous);
    REQUIRE(pair[1] < 1.0f);
    REQUIRE(pair[0] == -pair[1] * 0.5f);
    previous = pair[1];
  }
}

}  // namespace rex::audio

TEST_CASE("XMA direct PCM output reproduces adjacent 512-sample frames", "[audio]") {
  using Frames = rex::audio::xma::PcmAssembler<512, 192>;
  Frames pcm;
  CHECK(pcm.size_bytes() == 0);
  unsigned previous_channels = 0;
  for (unsigned frame = 0; frame < 100; ++frame) {
    if (frame % 11 == 3) {
      pcm.Reset();
      previous_channels = 0;
      CHECK(pcm.size_bytes() == 0);
    }
    const unsigned channels = (frame / 7) % 2 + 1;
    auto sample = [](unsigned f, unsigned i, unsigned channel) {
      return int16_t(((f * 512 + i) * 2 + channel) % 32767);
    };
    unsigned writes = 0;
    const bool ready = pcm.Append(channels == 2, [&](uint32_t start, uint32_t count, int16_t* out) {
      REQUIRE(start + count <= 512);
      writes += count;
      for (uint32_t i = 0; i < count; ++i) {
        for (unsigned c = 0; c < channels; ++c) {
          *out++ = sample(frame, start + i, c);
        }
      }
    });
    REQUIRE(ready == (channels == previous_channels));
    REQUIRE(writes == (ready ? 512 : 320));
    REQUIRE(pcm.size_bytes() == (ready ? 1024 * channels : 0));
    if (ready) {
      std::array<int16_t, 1024> expected{};
      for (unsigned i = 0; i < 512; ++i) {
        for (unsigned c = 0; c < channels; ++c) {
          expected[i * channels + c] = i < 320 ? sample(frame - 1, i + 192, c)
                                                : sample(frame, i - 320, c);
        }
      }
      // The decoder may be called repeatedly to consume one block at a time.
      for (uint32_t off = 0; off < pcm.size_bytes(); off += 256) {
        CHECK(std::memcmp(pcm.data() + off, expected.data() + off / 2, 256) == 0);
      }
    }
    previous_channels = channels;
  }
}
