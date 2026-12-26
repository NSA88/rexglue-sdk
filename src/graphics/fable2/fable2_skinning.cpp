#include "fable2_skinning.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#if defined(__AVX2__) && defined(__F16C__)
#include <immintrin.h>
#endif
#include <cstring>

#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/types.h>

namespace rex::graphics::fable2 {

namespace {

constexpr uint32_t kOutputDwords = 5;
constexpr uint32_t kVertexDwords = 7;
constexpr uint32_t kBoneDwords = 6;
constexpr uint32_t kMaxVertices = 1u << 20;

uint32_t ReadBigEndian(const uint8_t* bytes) {
  uint32_t value;
  std::memcpy(&value, bytes, sizeof(value));
  return rex::byte_swap(value);
}

void WriteBigEndian(uint8_t* bytes, uint32_t value) {
  value = rex::byte_swap(value);
  std::memcpy(bytes, &value, sizeof(value));
}

float HalfToFloat(uint32_t half) {
  const uint32_t sign = (half & 0x8000) << 16;
  const uint32_t exponent = (half >> 10) & 0x1F;
  const uint32_t mantissa = half & 0x3FF;
  uint32_t bits;
  if (exponent == 0x1F) {
    bits = sign | 0x7F800000 | (mantissa << 13);
  } else if (exponent) {
    bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
  } else if (mantissa) {
    float value = float(mantissa) * (1.0f / 16777216.0f);
    return sign ? -value : value;
  } else {
    bits = sign;
  }
  float result;
  std::memcpy(&result, &bits, sizeof(result));
  return result;
}

struct Half4 {
  float x, y, z, w;
};

Half4 ReadHalf4(const uint8_t* bytes) {
  const uint32_t a = ReadBigEndian(bytes);
  const uint32_t b = ReadBigEndian(bytes + 4);
  return {HalfToFloat(a & 0xFFFF), HalfToFloat(a >> 16), HalfToFloat(b & 0xFFFF),
          HalfToFloat(b >> 16)};
}

#if defined(__AVX2__) && defined(__F16C__)
// Rows are stored as half-precision values on Xbox. Each input dword
// contains two halves in reverse order. Keep the scalar NaN path so even
// signaling NaNs retain their original payload when unpacked.
inline __m128 DecodeHalf4(const uint8_t* src, bool& finite) {
  const __m128i be = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src));
  const __m128i halves = _mm_shuffle_epi8(be, _mm_setr_epi8(
      3, 2, 1, 0, 7, 6, 5, 4, -1, -1, -1, -1, -1, -1, -1, -1));
  const __m128i exponent = _mm_set1_epi16(0x7c00);
  if (_mm_movemask_epi8(_mm_cmpeq_epi16(_mm_and_si128(halves, exponent), exponent))) {
    finite = false;
    const Half4 v = ReadHalf4(src);
    return _mm_setr_ps(v.x, v.y, v.z, v.w);
  }
  return _mm_cvtph_ps(halves);
}

struct alignas(16) BoneColumns {
  __m128 x, y, z, w;
};

inline __m256 PositionAndNormal(float position, float normal) {
  return _mm256_set_m128(_mm_set1_ps(normal), _mm_set1_ps(position));
}
#endif

float SignedField(uint32_t packed, uint32_t offset, uint32_t width, bool no_zero) {
  const int32_t value = int32_t(packed << (32 - offset - width)) >> (32 - width);
  if (no_zero) {
    return (float(value) * 2.0f + 1.0f) * (1.0f / float((uint32_t(1) << width) - 1));
  }
  return std::max(float(value) * (1.0f / float((uint32_t(1) << (width - 1)) - 1)), -1.0f);
}

uint32_t PackSignedInteger(float value, uint32_t width, uint32_t offset) {
  if (std::isnan(value)) {
    value = 0.0f;
  }
  const float largest = float((uint32_t(1) << (width - 1)) - 1);
  value = std::min(std::max(value, -1.0f - largest), largest);
  const int32_t rounded = int32_t(value + std::copysign(0.5f, value));
  return (uint32_t(rounded) & ((uint32_t(1) << width) - 1)) << offset;
}

float XenosMul(float a, float b) { return (a == 0.0f || b == 0.0f) ? 0.0f : a * b; }

#if defined(__AVX2__) && defined(__F16C__)
// Pack the three normal components and the repeated X field together.
// Match PackSignedInteger's clamp and signed half-unit bias before truncating.
// Converting directly with round-to-nearest changes some half-unit boundaries.
inline uint32_t PackNormal(float x, float y, float z) {
  const __m128 xyzx = _mm_setr_ps(x, y, z, x);
  // Classify by bits like std::isnan, without an invalid exception on signaling NaNs.
  const __m128i mag = _mm_and_si128(_mm_castps_si128(xyzx), _mm_set1_epi32(0x7fffffff));
  const __m128i nan = _mm_cmpgt_epi32(mag, _mm_set1_epi32(0x7f800000));
  const __m128 clean = _mm_andnot_ps(_mm_castsi128_ps(nan), xyzx);
  const __m128 lo = _mm_setr_ps(-512.0f, -512.0f, -512.0f, -2.0f);
  const __m128 hi = _mm_setr_ps(511.0f, 511.0f, 511.0f, 1.0f);
  const __m128 clamped = _mm_min_ps(_mm_max_ps(clean, lo), hi);
  const __m128 sign = _mm_and_ps(clamped, _mm_set1_ps(-0.0f));
  const __m128 bias = _mm_or_ps(_mm_set1_ps(0.5f), sign);
  const __m128i rounded = _mm_cvttps_epi32(_mm_add_ps(clamped, bias));
  const __m128i masked = _mm_and_si128(rounded, _mm_setr_epi32(1023, 1023, 1023, 3));
  const __m128i parts = _mm_sllv_epi32(masked, _mm_setr_epi32(0, 10, 20, 30));
  const __m128i pairs = _mm_or_si128(parts, _mm_srli_si128(parts, 8));
  return uint32_t(_mm_cvtsi128_si32(_mm_or_si128(pairs, _mm_srli_si128(pairs, 4))));
}

// Report success only when the entire draw can be computed without a
// non-finite value. A partial buffer is never published to guest memory.
[[clang::noinline]] bool TrySkinHaswell(const uint8_t* vertices, const uint8_t* bones,
    uint32_t vertex_count, uint32_t index_offset, uint32_t bone_count, bool normal_no_zero,
    std::vector<uint8_t>& output) {
  // Vertex indices are unsigned bytes, even if the buffer is larger.
  alignas(32) BoneColumns columns[256];
  bool finite = true;
  for (uint32_t bone = 0; bone < std::min(bone_count, 256u); ++bone) {
    const uint8_t* raw = bones + size_t(bone) * kBoneDwords * 4;
    __m128 a = DecodeHalf4(raw, finite);
    __m128 b = DecodeHalf4(raw + 8, finite);
    __m128 c = DecodeHalf4(raw + 16, finite);
    if (!finite) return false;
    __m128 d = _mm_setzero_ps();
    _MM_TRANSPOSE4_PS(a, b, c, d);
    columns[bone] = {a,b,c,d};
  }
  output.resize(size_t(vertex_count) * kOutputDwords * 4);
  for (uint32_t i = 0; i < vertex_count; ++i) {
    const uint8_t* vertex = vertices + size_t(i + index_offset) * kVertexDwords * 4;
    Half4 p;
    const __m128 decoded = DecodeHalf4(vertex, finite);
    if (!finite) return false;
    static_assert(sizeof(p)==sizeof(decoded));
    std::memcpy(&p, &decoded, sizeof(p));
    const uint32_t packed_normal = ReadBigEndian(vertex + 8);
    const float nx = SignedField(packed_normal, 0, 11, normal_no_zero);
    const float ny = SignedField(packed_normal, 11, 11, normal_no_zero);
    const float nz = SignedField(packed_normal, 22, 10, normal_no_zero);
    const uint32_t bone_indices = ReadBigEndian(vertex + 12);
    const uint32_t bone_weights = ReadBigEndian(vertex + 16);

    // Low half: XYZ position. High half: XYZ normal. Match the exact
    // order of the scalar operations, including the final weighting.
    const __m256 zw = PositionAndNormal(p.w, nz);
    const __m256 xy = PositionAndNormal(p.y, nx);
    const __m256 yx = PositionAndNormal(p.x, ny);
    __m256 accum = _mm256_setzero_ps();
    for (uint32_t b = 0; b < 4; ++b) {
      const uint32_t bone = (bone_indices >> (b * 8)) & 0xFF;
      if (bone >= bone_count) return false;
      const uint32_t wb = (bone_weights >> (b * 8)) & 0xFF;
      const BoneColumns& c = columns[bone];
      const __m256 a = _mm256_mul_ps(_mm256_broadcast_ps(&c.w), zw);
      const __m256 d = _mm256_mul_ps(_mm256_broadcast_ps(&c.y), xy);
      const __m256 e = _mm256_mul_ps(_mm256_broadcast_ps(&c.x), yx);
      __m256 pn = _mm256_add_ps(_mm256_add_ps(a, d), e);
      pn = _mm256_insertf128_ps(pn, _mm_add_ps(_mm256_castps256_ps128(pn), c.z), 0);
      const __m256 weight = _mm256_set1_ps(float(wb) * (1.0f / 255.0f));
      accum = _mm256_add_ps(accum, _mm256_mul_ps(pn, weight));
    }
    alignas(16) float position[4], normal[4];
    _mm_store_ps(position, _mm256_castps256_ps128(accum));
    _mm_store_ps(normal, _mm256_extractf128_ps(accum, 1));
    const float scale = 1.0f / std::sqrt(std::fabs(normal[0] * normal[0] + normal[2] * normal[2] +
                                                   normal[1] * normal[1]));
    const float out_x = XenosMul(normal[0], scale) * 511.0f;
    const float out_y = XenosMul(normal[1], scale) * 511.0f;
    const float out_z = XenosMul(normal[2], scale) * 511.0f;

    uint8_t* element = output.data() + size_t(i) * kOutputDwords * 4;
    for (uint32_t row = 0; row < 3; ++row) {
      uint32_t bits;
      std::memcpy(&bits, &position[row], sizeof(bits));
      WriteBigEndian(element + row * 4, bits);
    }
    // Decoding and re-encoding the two 16-bit floats keeps their bytes.
    std::memcpy(element + 12, vertex + 20, 4);
    WriteBigEndian(element + 16, PackNormal(out_x, out_y, out_z));
  }

  return true;
}
#endif

using SkinClock = std::chrono::steady_clock;

bool SkinStatsEnabled() {
  static const bool enabled = [] {
    const char* setting = std::getenv("FABLE_N8_NPC_STATS");
    return setting && std::strcmp(setting, "1") == 0;
  }();
  return enabled;
}

// The command processor owns the draw on each thread. Keep the counters local
// and convert the total once so sub-microsecond calls are not rounded away.
struct SkinWindow {
  SkinClock::time_point start;
  uint64_t calls = 0, vertices = 0, failed = 0;
  SkinClock::duration total{}, longest{};

  void Record(SkinClock::time_point begin, SkinClock::time_point end, bool ok, uint32_t count) {
    ++calls;
    vertices += ok ? count : 0;
    failed += !ok;
    total += end - begin;
    longest = std::max(longest, end - begin);
    if (end - start < std::chrono::seconds(5)) {
      return;
    }
    const auto us = [](SkinClock::duration dt) {
      return std::chrono::duration_cast<std::chrono::microseconds>(dt).count();
    };
    REXGPU_INFO("[npc-skin] calls={} vertices={} total_us={} max_us={} window_us={} failed={}",
                calls, vertices, us(total), us(longest), us(end - start), failed);
    *this = SkinWindow{end};
  }
};

bool ComputeSkinningImpl(const RegisterFile& regs, memory::Memory& memory,
                        const Shader& vertex_shader, std::vector<uint8_t>* capture,
                        uint32_t& written_start, uint32_t& written_length) {
  const uint32_t constant_base = regs.Get<reg::SQ_VS_CONST>().base;
  const auto is_stream = [&](const xenos::xe_gpu_memexport_stream_t& stream,
                             xenos::ColorFormat format, xenos::Endian128 endian,
                             xenos::SurfaceNumberFormat number_format) {
    return stream.const_0x1 == 0x1 && stream.const_0x4b0 == 0x4B0 && stream.const_0x96 == 0x96 &&
           stream.format == format && stream.endianness == endian &&
           stream.num_format == number_format && !stream.red_blue_swap;
  };
  const xenos::xe_gpu_memexport_stream_t position_stream =
      regs.GetMemExportStream(constant_base + 8);
  const xenos::xe_gpu_memexport_stream_t normal_stream =
      regs.GetMemExportStream(constant_base + 46);
  const xenos::xe_gpu_memexport_stream_t uv_stream = regs.GetMemExportStream(constant_base + 47);
  if (!is_stream(position_stream, xenos::ColorFormat::k_32_FLOAT, xenos::Endian128::k8in32,
                 xenos::SurfaceNumberFormat::kFloat) ||
      !is_stream(normal_stream, xenos::ColorFormat::k_2_10_10_10, xenos::Endian128::k8in32,
                 xenos::SurfaceNumberFormat::kSignedInteger) ||
      !is_stream(uv_stream, xenos::ColorFormat::k_16_16_FLOAT, xenos::Endian128::k8in16,
                 xenos::SurfaceNumberFormat::kFloat) ||
      position_stream.base_address != normal_stream.base_address ||
      position_stream.base_address != uv_stream.base_address) {
    return false;
  }

  const auto& bindings = vertex_shader.vertex_bindings();
  if (bindings.size() != 2 || bindings[0].stride_words != kVertexDwords ||
      bindings[1].stride_words != kBoneDwords) {
    return false;
  }
  bool normal_no_zero = false;
  for (const auto& attribute : bindings[0].attributes) {
    if (attribute.fetch_instr.attributes.data_format == xenos::VertexFormat::k_10_11_11) {
      normal_no_zero = attribute.fetch_instr.attributes.signed_rf_mode ==
                       xenos::SignedRepeatingFractionMode::kNoZero;
    }
  }
  const xenos::xe_gpu_vertex_fetch_t vertex_fetch = regs.GetVertexFetch(bindings[0].fetch_constant);
  const xenos::xe_gpu_vertex_fetch_t bone_fetch = regs.GetVertexFetch(bindings[1].fetch_constant);
  if (vertex_fetch.endian != xenos::Endian::k8in32 || bone_fetch.endian != xenos::Endian::k8in32) {
    return false;
  }

  const auto draw_initiator = regs.Get<reg::VGT_DRAW_INITIATOR>();
  const uint32_t vertex_count = draw_initiator.num_indices;
  const uint32_t index_offset = regs.Get<reg::VGT_INDX_OFFSET>().indx_offset;
  if (draw_initiator.source_select != xenos::SourceSelect::kAutoIndex || !vertex_count ||
      vertex_count > kMaxVertices ||
      uint64_t(vertex_count + index_offset) * kOutputDwords > position_stream.index_count ||
      uint64_t(vertex_count + index_offset) * kVertexDwords > vertex_fetch.size) {
    return false;
  }
  const uint32_t bone_count = uint32_t(bone_fetch.size) / kBoneDwords;

  const uint8_t* vertices = memory.TranslatePhysical<const uint8_t*>(vertex_fetch.address << 2);
  const uint8_t* bones = memory.TranslatePhysical<const uint8_t*>(bone_fetch.address << 2);
  uint8_t* destination = memory.TranslatePhysical<uint8_t*>(
      uint32_t(position_stream.base_address + index_offset * kOutputDwords) << 2);
  if (!vertices || !bones || !destination) {
    return false;
  }

  // The bone matrices are handled by the PC path when all inputs are finite.
  static thread_local std::vector<uint8_t> output_scratch;
  std::vector<uint8_t> output_capture;
  std::vector<uint8_t>& output = capture ? output_capture : output_scratch;
#if defined(__AVX2__) && defined(__F16C__)
  if (!TrySkinHaswell(vertices, bones, vertex_count, index_offset, bone_count, normal_no_zero,
                      output))
#endif
  {
    // The bone matrices (three rows of four half floats each), decoded once
    // instead of for every vertex that uses them.
    static thread_local std::vector<Half4> bone_rows;
    bone_rows.resize(size_t(bone_count) * 3);
    for (uint32_t bone = 0; bone < bone_count; ++bone) {
      for (uint32_t row = 0; row < 3; ++row) {
        bone_rows[size_t(bone) * 3 + row] =
            ReadHalf4(bones + size_t(bone) * kBoneDwords * 4 + row * 8);
      }
    }

    output.resize(size_t(vertex_count) * kOutputDwords * 4);
    for (uint32_t i = 0; i < vertex_count; ++i) {
      const uint8_t* vertex = vertices + size_t(i + index_offset) * kVertexDwords * 4;
      const Half4 p = ReadHalf4(vertex);
      const uint32_t packed_normal = ReadBigEndian(vertex + 8);
      const float nx = SignedField(packed_normal, 0, 11, normal_no_zero);
      const float ny = SignedField(packed_normal, 11, 11, normal_no_zero);
      const float nz = SignedField(packed_normal, 22, 10, normal_no_zero);
      const uint32_t bone_indices = ReadBigEndian(vertex + 12);
      const uint32_t bone_weights = ReadBigEndian(vertex + 16);

      float position[3] = {};
      float normal[3] = {};
      for (uint32_t b = 0; b < 4; ++b) {
        const uint32_t bone = (bone_indices >> (b * 8)) & 0xFF;
        if (bone >= bone_count) {
          return false;
        }
        const float weight = float((bone_weights >> (b * 8)) & 0xFF) * (1.0f / 255.0f);
        const Half4* const bone_matrix = &bone_rows[size_t(bone) * 3];
        for (uint32_t row = 0; row < 3; ++row) {
          const Half4& m = bone_matrix[row];
          position[row] += (m.w * p.w + m.y * p.y + m.x * p.x + m.z) * weight;
          normal[row] += (nz * m.w + nx * m.y + ny * m.x) * weight;
        }
      }
      const float scale = 1.0f / std::sqrt(std::fabs(normal[0] * normal[0] + normal[2] * normal[2] +
                                                     normal[1] * normal[1]));
      const float out_x = XenosMul(normal[0], scale) * 511.0f;
      const float out_y = XenosMul(normal[1], scale) * 511.0f;
      const float out_z = XenosMul(normal[2], scale) * 511.0f;

      uint8_t* element = output.data() + size_t(i) * kOutputDwords * 4;
      for (uint32_t row = 0; row < 3; ++row) {
        uint32_t bits;
        std::memcpy(&bits, &position[row], sizeof(bits));
        WriteBigEndian(element + row * 4, bits);
      }
      // Decoding and re-encoding the two 16-bit floats keeps their bytes.
      std::memcpy(element + 12, vertex + 20, 4);
      WriteBigEndian(element + 16, PackSignedInteger(out_x, 10, 0) | PackSignedInteger(out_y, 10, 10) |
                                       PackSignedInteger(out_z, 10, 20) |
                                       PackSignedInteger(out_x, 2, 30));
    }

  }

  if (capture) {
    *capture = std::move(output);
  } else {
    std::memcpy(destination, output.data(), output.size());
    written_start = uint32_t(position_stream.base_address + index_offset * kOutputDwords) << 2;
    written_length = uint32_t(output.size());
  }
  return true;
}

}  // namespace

bool ComputeFable2Skinning(const RegisterFile& regs, memory::Memory& memory,
                           const Shader& vertex_shader, std::vector<uint8_t>* capture,
                           uint32_t& written_start, uint32_t& written_length) {
  // Timings include validation and publication of the CPU result. Diagnostic
  // capture buffers are not submitted draws and do not enter these totals.
  const bool measure = !capture && SkinStatsEnabled();
  const auto begin = measure ? SkinClock::now() : SkinClock::time_point{};
  const bool ok = ComputeSkinningImpl(regs, memory, vertex_shader, capture, written_start,
                                      written_length);
  if (measure) {
    const auto end = SkinClock::now();
    static thread_local SkinWindow window{begin};
    window.Record(begin, end, ok, ok ? written_length / (kOutputDwords * 4) : 0);
  }
  return ok;
}

}  // namespace rex::graphics::fable2
