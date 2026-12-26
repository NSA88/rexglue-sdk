// Private diagnostic for the Fable II test build. Never writes guest query data.
#pragma once
#include <array>
#include <windows.h>
#include <bit>
#include <memory>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rex::graphics::vulkan {
class LightProbe {
 public:
  static constexpr uint64_t kHalo = 0xD72FD0903CCE7DD6ull;
  static constexpr uint32_t kBlocks = 8, kSlots = 128;
  struct Draw {
    uint64_t frame, shader;
    uint32_t vertices, texture, bound, depth, blend, color, pass;
    uint32_t rgba[4];
    uint32_t constant_matches;
    uint32_t counters[4];  // Particle draws and vertices, skips, placeholders on swap.
    uint32_t other_pages[4], mask, prep_us, request_us, ambient;
  };
  struct Record {
    Draw draw;
    int64_t when;
    int64_t samples;
    uint64_t gpu_ns;  // UINT64_MAX when either timestamp was unavailable.
    uint32_t kind, sequence;
  };
  static_assert(sizeof(Record) == 144);
  static constexpr uint32_t kCapacity = 393216;
  static constexpr uint32_t kTimingEnd = 127, kTimingStart = 128;
  enum Kind : uint32_t { kSwap = 1, kDraw, kNested, kNoSlot, kUnavailable };

  template<class Device>
  void Open(const Device* device) {
    wchar_t path[1024]{};
    const DWORD n = GetEnvironmentVariableW(L"FABLE_FLAME_LOG", path, 1024);
    if (n < 4 || n >= 1024 || (path[0] != L'D' && path[0] != L'd') ||
        path[1] != L':' || path[2] != L'\\') return;
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    HANDLE map = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0,
                                    DWORD(sizeof(Record) * kCapacity), nullptr);
    CloseHandle(file);
    if (!map) return;
    view_ = static_cast<unsigned char*>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, 0));
    CloseHandle(map);
    if (!view_) return;
    blocks_ = std::make_unique<Block[]>(kBlocks);
    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_OCCLUSION;
    info.queryCount = kBlocks * kSlots;
    if (device->properties().occlusionQueryPrecise &&
        device->functions().vkCreateQueryPool(device->device(), &info, nullptr, &pool_) != VK_SUCCESS) {
      pool_ = VK_NULL_HANDLE;
    }
  }

  template<class Device>
  void Close(const Device* device, uint64_t completed) {
    Drain(device, completed);
    if (pool_) device->functions().vkDestroyQueryPool(device->device(), pool_, nullptr);
    if (view_) UnmapViewOfFile(view_);
    *this = LightProbe{};
  }

  bool enabled() const { return view_ && lines_ < kCapacity; }
  static bool Particle(uint64_t hash) {
    switch (hash) {
      case 0x8d2cb9bc0f8d6bdaull:  // Face-me displacement.
      case 0xdbfd88a80edbce36ull: case 0xe60259ee0391a7f2ull: case 0xff19ce696f916e0cull:
      case 0xc300519ec8915346ull: case 0xcdd7d1cc2abd4a34ull: case 0xc14e33dfc80e5e14ull:
      case 0xa753a2072f78f00full: case 0xbb432a3fdce052d6ull: case 0x8a19a725751ab2faull:
        return true;
    }
    return false;
  }

  // Local counters only. A depth-only draw is not necessarily a shadow caster.
  // Summarize actual pass inputs without inserting additional queries.
  void DepthPass(uint32_t pitch, uint32_t vertices) {
    ++inputs_.vertices;
    inputs_.texture += vertices;
    inputs_.bound = inputs_.bound > pitch ? inputs_.bound : pitch;
  }
  void Sample(uint32_t format, uint32_t width, uint32_t height, uint32_t page, bool bound) {
    if (format == 22 || format == 23) {
      ++inputs_.depth;
      inputs_.rgba[0] += !bound;
      if (width == height) ++inputs_.rgba[1];
      inputs_.other_pages[0] |= 1u << (page % 32);
      inputs_.mask = inputs_.mask > width ? inputs_.mask : width;
    } else if (format == 32 && height > 1) {
      ++inputs_.blend;
      inputs_.rgba[2] += !bound;
    } else if ((format == 32 || format == 6) && height == 1) {
      ++inputs_.color;
      inputs_.rgba[3] += !bound;
    }
  }
  void Swap(uint64_t frame, uint32_t rechecks = 0, uint32_t races = 0,
            uint32_t depth_transfers = 0) {
    if (!enabled()) return;
    Draw summary = inputs_;
    inputs_ = {};
    summary.pass = rechecks;
    summary.other_pages[1] = races;
    summary.other_pages[2] = depth_transfers;
    summary.ambient = 0x4C495431;  // LIT1
    summary.frame = frame;
    summary.counters[0] = particle_draws_;
    summary.counters[1] = particle_vertices_;
    summary.counters[2] = skipped_tiles_;
    summary.counters[3] = dropped_;
    Write(summary, kSwap, -1, Now());
    particle_vertices_ = particle_draws_ = skipped_tiles_ = dropped_ = 0;
  }
  void ParticleDraw(uint32_t n) { particle_vertices_ += n; ++particle_draws_; }
  void SkipTile() { ++skipped_tiles_; }
  void Dropped() { ++dropped_; }

  // Reset only outside render passes. Leave busy blocks alone and never wait.
  template<class Commands>
  void Submission(Commands* commands, uint64_t serial) {
    active_ = nullptr;
    if (!enabled() || !pool_ || !armed_) return;
    Block& b = blocks_[serial % kBlocks];
    if (b.used) return;
    b.first = uint32_t(serial % kBlocks) * kSlots;
    b.serial = serial;
    active_ = &b;
    commands->CmdVkResetQueryPool(pool_, b.first, kSlots);
  }

  template<class Commands>
  bool Begin(Commands* commands, const Draw& entry, bool guest_query) {
    if (!enabled()) return false;
    armed_ = true;
    if (guest_query || !active_ || active_->used >= kSlots) {
      Write(entry, guest_query ? kNested : kNoSlot, -1, Now());
      return false;
    }
    const uint32_t slot = active_->used++;
    active_->rows[slot] = {entry, Now(), UINT64_MAX};
    commands->SetTimestampCategory(kTimingStart + slot);
    commands->CmdVkBeginQuery(pool_, active_->first + slot, VK_QUERY_CONTROL_PRECISE_BIT);
    return true;
  }
  template<class Commands>
  void End(Commands* commands) {
    commands->SetTimestampCategory(kTimingEnd);
    commands->CmdVkEndQuery(pool_, active_->first + active_->used - 1);
  }

  void Timing(uint64_t serial, uint32_t slot, uint64_t ns) {
    if (!blocks_) return;
    auto& b = blocks_[serial % kBlocks];
    if (b.serial == serial && slot < b.used) b.rows[slot].gpu_ns = ns;
  }

  template<class Device>
  void Drain(const Device* device, uint64_t completed) {
    if (!pool_) return;
    for (uint32_t j = 0; j < kBlocks; ++j) {
      auto& b = blocks_[j];
      if (!b.used || b.serial > completed) continue;
      uint64_t samples[kSlots];
      const bool ok = device->functions().vkGetQueryPoolResults(
          device->device(), pool_, b.first, b.used, sizeof(uint64_t) * b.used, samples,
          sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
      for (uint32_t i = 0; i < b.used; ++i) {
        Write(b.rows[i].draw, ok ? kDraw : kUnavailable, ok ? int64_t(samples[i]) : -1,
              b.rows[i].when, b.rows[i].gpu_ns);
      }
      b.used = 0;
    }
  }
 private:
  static int64_t Now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
  }
  // Fixed-size local records. No file formatting, explicit flush or resize on the draw thread.
  void Write(const Draw& d, Kind kind, int64_t samples, int64_t when, uint64_t ns = UINT64_MAX) {
    if (!enabled()) return;
    Record r{d, when, samples, ns, kind, lines_ + 1};
    std::memcpy(view_ + size_t(lines_) * sizeof(r), &r, sizeof(r));
    ++lines_;
  }
  struct Entry { Draw draw; int64_t when; uint64_t gpu_ns; };
  struct Block {
    uint64_t serial = 0;
    uint32_t first = 0, used = 0;
    Entry rows[kSlots];
  };
  std::unique_ptr<Block[]> blocks_;
  Block* active_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  unsigned char* view_ = nullptr;
  uint32_t particle_vertices_ = 0, particle_draws_ = 0, skipped_tiles_ = 0, dropped_ = 0, lines_ = 0;
  Draw inputs_{};
  bool armed_ = false;
};
}  // namespace rex::graphics::vulkan
