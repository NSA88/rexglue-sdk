#include <catch2/catch_test_macros.hpp>

#include "input/device_refresh.h"

using namespace rex::input;

TEST_CASE("Stable devices preserve player slots while metadata refreshes", "[input]") {
  std::vector<uint8_t> fresh;
  std::vector<size_t> order;
  std::vector<DeviceInfo> current(3);
  for (unsigned i = 0; i < 3; ++i) {
    current[i].id = static_cast<DeviceId>(10 + i);
    current[i].ordinal = i + 1;
  }
  current[2].synthetic = true;
  current[2].ordinal = detail::kSyntheticOrdinal;
  auto seen = current;
  auto assign = [&] { return detail::AssignDeviceOrdinals(current, seen, fresh, order); };
  SECTION("No sorting or scratch storage for stable membership") {
    seen[0].name = "New name";
    for (auto& device : seen) device.ordinal = 0;
    const auto result = assign();
    CHECK_FALSE(result.needs_rebuild);
    CHECK_FALSE(result.membership_changed);
    CHECK(fresh.empty());
    CHECK(order.empty());
    CHECK(seen[0].name == "New name");
    for (size_t i = 0; i < seen.size(); ++i) CHECK(seen[i].ordinal == current[i].ordinal);
  }
  SECTION("Reorder and disconnect") {
    std::swap(seen[0], seen[1]);
    CHECK(assign().needs_rebuild);
    REQUIRE(order.size() == 3);
    CHECK(order[0] == 1);
    seen.erase(seen.begin());
    CHECK(assign().removed);
    CHECK(seen[0].ordinal == 1);
  }
  SECTION("Physical and synthetic sources cannot inherit one another's slots") {
    seen[0].synthetic = true;
    seen[2].synthetic = false;
    CHECK(assign().membership_changed);
    CHECK(seen[0].ordinal == detail::kSyntheticOrdinal);
    CHECK(seen[1].ordinal == 2);
    CHECK(seen[2].ordinal == 0);
  }
}
