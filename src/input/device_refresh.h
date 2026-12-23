// Ordinal assignment and order check for InputSystem::RefreshDevices.
//
// The guest polls XInput every frame from several threads. When the attached
// devices have not changed, the list must stay byte-for-byte equivalent to the
// previous refresh without sorting or rebuilding it. The slow path below is the
// original policy: carry forward ordinals by device id, give new physical pads
// the lowest free ordinal, park synthetic devices past every physical slot and
// order by ordinal with a stable sort.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

#include <rex/input/device.h>

namespace rex::input::detail {

// Synthetic devices are parked past every physical ordinal so they cannot push
// a real pad off guest user 0. SlotAssignment routes them by their synthetic
// flag and never reads this value.
constexpr uint32_t kSyntheticOrdinal = UINT32_MAX;

struct RefreshResult {
  bool membership_changed = false;  // a device appeared or disappeared
  bool removed = false;             // at least one previous device is gone
  bool needs_rebuild = false;       // order or membership differs from devices_
};

// `fresh` and `order` are caller-owned scratch vectors reused across refreshes.
inline RefreshResult AssignDeviceOrdinals(const std::vector<DeviceInfo>& current,
                                          std::vector<DeviceInfo>& seen,
                                          std::vector<uint8_t>& fresh,
                                          std::vector<size_t>& order) {
  RefreshResult result;
  fresh.assign(seen.size(), 0);
  result.membership_changed = seen.size() != current.size();

  // Carry forward ordinals already handed out, so a device keeps its guest user
  // when another pad is unplugged.
  for (size_t i = 0; i < seen.size(); ++i) {
    auto existing = std::find_if(current.begin(), current.end(),
                                 [&](const DeviceInfo& d) { return d.id == seen[i].id; });
    if (existing != current.end()) {
      seen[i].ordinal = existing->ordinal;
      continue;
    }
    fresh[i] = 1;
    result.membership_changed = true;
  }

  // Runs after the carry-forward pass so a new device cannot take an ordinal a
  // live one is still holding. Lowest free rather than a growing counter,
  // because a reconnected pad arrives as a new device and would otherwise walk
  // off the end of the guest users.
  for (size_t i = 0; i < seen.size(); ++i) {
    if (!fresh[i]) {
      continue;
    }
    // Only physical devices consume an ordinal, so the first pad to connect is
    // guest user 0 however many synthetic devices enumerated ahead of it.
    if (seen[i].synthetic) {
      seen[i].ordinal = kSyntheticOrdinal;
      fresh[i] = 0;
      continue;
    }
    auto taken = [&](uint32_t candidate) {
      for (size_t j = 0; j < seen.size(); ++j) {
        if (!fresh[j] && !seen[j].synthetic && seen[j].ordinal == candidate) {
          return true;
        }
      }
      return false;
    };
    uint32_t ordinal = 0;
    while (taken(ordinal)) {
      ++ordinal;
    }
    seen[i].ordinal = ordinal;
    fresh[i] = 0;
  }

  for (const auto& old : current) {
    if (std::none_of(seen.begin(), seen.end(),
                     [&](const DeviceInfo& d) { return d.id == old.id; })) {
      result.removed = true;
      result.membership_changed = true;
    }
  }

  // An unchanged enumeration already matches the sorted list: every ordinal was
  // carried forward, so the previous order is still the ordered one. Driver
  // order can still change without membership changing (for example two
  // synthetic devices with the same ordinal), so compare ids in sequence.
  bool same_order = !result.membership_changed && seen.size() == current.size();
  if (same_order) {
    for (size_t i = 0; i < seen.size(); ++i) {
      if (seen[i].id != current[i].id) {
        same_order = false;
        break;
      }
    }
  }
  if (same_order) {
    return result;
  }

  result.needs_rebuild = true;
  order.resize(seen.size());
  std::iota(order.begin(), order.end(), size_t{0});
  // Stable: synthetic devices share one ordinal, and their relative order
  // decides which answers GetCapabilities when no pad is attached.
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return seen[a].ordinal < seen[b].ordinal; });
  return result;
}

}  // namespace rex::input::detail
