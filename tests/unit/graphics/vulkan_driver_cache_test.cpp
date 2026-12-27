#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <vector>

#include "graphics/vulkan/n8_driver_cache.h"

TEST_CASE("Large Vulkan caches round trip outside the live copy budget", "[vulkan]") {
  namespace cache = rex::graphics::vulkan::n8;
  namespace fs = std::filesystem;
  constexpr size_t observed = 75321381;
  CHECK(cache::CanSnapshot(cache::kLiveLimit, false));
  CHECK_FALSE(cache::CanSnapshot(cache::kLiveLimit + 1, false));
  CHECK_FALSE(cache::CanSnapshot(observed, false));
  CHECK(cache::CanSnapshot(observed, true));
  CHECK(cache::CanSnapshot(cache::kLimit, true));
  CHECK_FALSE(cache::CanSnapshot(cache::kLimit + 1, true));
  CHECK_FALSE(cache::CanSnapshot(sizeof(VkPipelineCacheHeaderVersionOne), true));
  const auto dir = fs::temp_directory_path() /
      ("rex-vk-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  REQUIRE(fs::create_directory(dir));
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ec;
      fs::remove(path, ec);
      fs::remove(path.parent_path(), ec);
    }
  } cleanup{dir / "device.cache"};
  const auto& file = cleanup.path;
  cache::Identity id{1, 2, 3, {4}};
  VkPipelineCacheHeaderVersionOne vk{sizeof(vk), VK_PIPELINE_CACHE_HEADER_VERSION_ONE,
                                     id.vendor, id.device, {4}};
  std::vector<uint8_t> bytes(4096, 42);
  std::memcpy(bytes.data(), &vk, sizeof(vk));
  REQUIRE(cache::Write(file, id, bytes));
  REQUIRE(cache::Read(file, id).size == bytes.size());
  bytes.resize(observed, 17);
  REQUIRE(cache::Write(file, id, bytes));
  auto wrong = id;
  ++wrong.driver;
  CHECK_FALSE(bool(cache::Read(file, wrong)));
  ++wrong.vendor;
  CHECK_FALSE(cache::Write(file, wrong, bytes));
  {
    auto loaded = cache::Read(file, id);
    REQUIRE(bool(loaded));
    REQUIRE(loaded.size == bytes.size());
    CHECK(std::memcmp(bytes.data(), loaded.storage.get(), loaded.size) == 0);
  }
  std::ofstream(file, std::ios::binary | std::ios::app).put('X');
  CHECK_FALSE(bool(cache::Read(file, id)));
  fs::resize_file(file, sizeof(cache::FileHeader) + observed);
  std::fstream(file, std::ios::binary | std::ios::in | std::ios::out)
      .seekp(sizeof(cache::FileHeader) + observed - 1).put('Y');
  CHECK_FALSE(bool(cache::Read(file, id)));
  fs::resize_file(file, sizeof(cache::FileHeader));
  CHECK_FALSE(bool(cache::Read(file, id)));
}
