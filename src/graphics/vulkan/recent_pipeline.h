#pragma once

// The recording thread owns both slots. They point at stable map nodes,
// never at a snapshot of a handle being published by a compiler worker.
namespace rex::graphics::vulkan {
template <class Entry, class Key>
inline Entry* FindRecentPipeline(Entry** slots, const Key& key, bool& secondary) {
  secondary = false;
  if (slots[0] && slots[0]->first == key) return slots[0];
  if (!slots[1] || !(slots[1]->first == key)) return nullptr;
  auto* hit = slots[1];
  slots[1] = slots[0];
  slots[0] = hit;
  secondary = true;
  return hit;
}

template <class Entry>
inline void RememberPipeline(Entry** slots, Entry* entry) {
  if (slots[0] != entry) {
    slots[1] = slots[0];
    slots[0] = entry;
  }
}
}  // namespace rex::graphics::vulkan
