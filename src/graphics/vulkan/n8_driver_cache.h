// Vulkan's per-device object is distinct from shareable, game-specific XPSo data.
// Only used at startup and by the existing storage writer, never per draw.
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <span>
#include <rex/hash.h>
#include <rex/ui/vulkan/api.h>

namespace rex::graphics::vulkan::n8 {
// Keep the in-session copy budget separate from storage capacity. A full
// 1,293-pipeline preload already produces 72 MiB on some drivers.
constexpr size_t kLiveLimit = 48u << 20;
constexpr size_t kLimit = 128u << 20;
inline bool CanSnapshot(size_t size, bool lifecycle_boundary) {
  return size > sizeof(VkPipelineCacheHeaderVersionOne) &&
         size <= (lifecycle_boundary ? kLimit : kLiveLimit);
}
struct Blob {
  std::unique_ptr<uint8_t[]> storage;
  size_t size = 0;
  explicit operator bool() const { return storage != nullptr; }
};
struct Identity {
  uint32_t driver, vendor, device;
  uint8_t uuid[VK_UUID_SIZE];
};
struct FileHeader {
  uint32_t magic, version;
  Identity id;
  uint32_t bytes;
  uint64_t checksum;
};
static_assert(sizeof(Identity) == 28 && sizeof(FileHeader) == 48);
constexpr uint32_t kMagic = 0x3843564E;
inline bool Compatible(const Identity& id, const uint8_t* data, size_t size) {
  VkPipelineCacheHeaderVersionOne vk{};
  if (size <= sizeof(vk) || size > kLimit) return false;
  std::memcpy(&vk, data, sizeof(vk));
  return vk.headerSize == sizeof(vk) &&
         vk.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
         vk.vendorID == id.vendor && vk.deviceID == id.device &&
         !std::memcmp(vk.pipelineCacheUUID, id.uuid, VK_UUID_SIZE);
}
inline Blob Read(const std::filesystem::path& path, const Identity& id) {
  FileHeader h{};
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  const auto length = in.tellg();
  if (!in.seekg(0) || !in.read(reinterpret_cast<char*>(&h), sizeof(h)) ||
      h.magic != kMagic || h.version != 1 || std::memcmp(&h.id, &id, sizeof(id)) ||
      !CanSnapshot(h.bytes, true) ||
      length != std::streampos(sizeof(h) + h.bytes)) return {};
  Blob data{std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[h.bytes]), h.bytes};
  if (!data || !in.read(reinterpret_cast<char*>(data.storage.get()), h.bytes) ||
      in.peek() != EOF || !Compatible(id, data.storage.get(), h.bytes) ||
      XXH3_64bits(data.storage.get(), h.bytes) != h.checksum) return {};
  return data;
}
inline bool Write(const std::filesystem::path& path, const Identity& id,
                  std::span<const uint8_t> data) {
  if (!Compatible(id,data.data(),data.size())) return false;
  const FileHeader h{kMagic,1,id,uint32_t(data.size()),XXH3_64bits(data.data(),data.size())};
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(),ec);
  if (ec) return false;
  auto tmp = path;
  tmp += ".tmp";
  std::ofstream out(tmp,std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(reinterpret_cast<const char*>(&h),sizeof(h));
  out.write(reinterpret_cast<const char*>(data.data()),data.size());
  out.close();
  if (!out) return false;
  std::filesystem::rename(tmp,path,ec);
  return !ec;
}
}  // namespace rex::graphics::vulkan::n8
