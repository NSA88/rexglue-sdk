// Private diagnostic for the Fable II test build. Never writes guest query data.
#pragma once
#include <array>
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
    uint32_t counters[4];
  };

  template<class Device>
  void Open(const Device* device) {
    const char* path = std::getenv("FABLE_LIGHT_LOG");
    if (!path || !*path) return;
    file_ = std::fopen(path, "wx");
    if (!file_) return;
    blocks_ = std::make_unique<Block[]>(kBlocks);
    std::setvbuf(file_, nullptr, _IOFBF, 65536);
    std::fputs("unix_us,frame,kind,ps,vertices,texture_page,bound,depth,blend,colorcontrol,pass,"
               "r,g,b,a,constant_matches,samples,particle_draws,particle_vertices,tile_skips,placeholders\n", file_);
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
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
    if (file_) std::fclose(file_);
    *this = LightProbe{};
  }

  bool enabled() const { return file_ && lines_ < 180000; }
  static bool Particle(uint64_t hash) {
    switch (hash) {
      case 0xdbfd88a80edbce36ull: case 0xe60259ee0391a7f2ull: case 0xff19ce696f916e0cull:
      case 0xc300519ec8915346ull: case 0xcdd7d1cc2abd4a34ull: case 0xc14e33dfc80e5e14ull:
      case 0xa753a2072f78f00full: case 0xbb432a3fdce052d6ull: case 0x8a19a725751ab2faull:
        return true;
    }
    return false;
  }

  void Swap(uint64_t frame) {
    if (!enabled()) return;
    Draw summary{};
    summary.frame = frame;
    summary.counters[0] = particle_draws_;
    summary.counters[1] = particle_vertices_;
    summary.counters[2] = skipped_tiles_;
    summary.counters[3] = dropped_;
    Write(summary, "swap", -1, Now());
    particle_vertices_ = particle_draws_ = skipped_tiles_ = dropped_ = 0;
    if (!(frame % 60)) std::fflush(file_);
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
      Write(entry, guest_query ? "guest" : "unmeasured", -1, Now());
      return false;
    }
    const uint32_t slot = active_->used++;
    active_->rows[slot] = {entry, Now()};
    commands->CmdVkBeginQuery(pool_, active_->first + slot, VK_QUERY_CONTROL_PRECISE_BIT);
    return true;
  }
  template<class Commands>
  void End(Commands* commands) {
    commands->CmdVkEndQuery(pool_, active_->first + active_->used - 1);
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
        Write(b.rows[i].draw, ok ? "halo" : "unavailable", ok ? int64_t(samples[i]) : -1,
              b.rows[i].when);
      }
      b.used = 0;
    }
  }
 private:
  static int64_t Now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
  }
  void Write(const Draw& d, const char* kind, int64_t samples, int64_t when) {
    if (!enabled()) return;
    ++lines_;
    std::fprintf(file_, "%lld,%llu,%s,%016llx,%u,%u,%u,%u,%u,%u,%u,%08x,%08x,%08x,%08x,%u,%lld,%u,%u,%u,%u\n",
                 (long long)when, (unsigned long long)d.frame, kind, (unsigned long long)d.shader,
                 d.vertices, d.texture, d.bound, d.depth, d.blend, d.color, d.pass,
                 d.rgba[0], d.rgba[1], d.rgba[2], d.rgba[3], d.constant_matches, (long long)samples,
                 d.counters[0], d.counters[1], d.counters[2], d.counters[3]);
  }
  struct Entry { Draw draw; int64_t when; };
  struct Block {
    uint64_t serial = 0;
    uint32_t first = 0, used = 0;
    Entry rows[kSlots];
  };
  std::unique_ptr<Block[]> blocks_;
  Block* active_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  FILE* file_ = nullptr;
  uint32_t particle_vertices_ = 0, particle_draws_ = 0, skipped_tiles_ = 0, dropped_ = 0, lines_ = 0;
  bool armed_ = false;
};
}  // namespace rex::graphics::vulkan
