#pragma once
#include <cstdint>
#include <cstring>

namespace rex::input {
// Owned and serialized by InputSystem. Guest P2 only. The assignment disconnects
// this slot in the front end. Neither input from P1 nor a held key can join.
struct N6Join {
  bool mixed = false;
  // A raw packet counter from one pad can be much larger than the other
  // one. max(packet1,packet2) then hides a new key press from the guest.
  struct Packet {
    uint8_t bytes[12]{};
    uint32_t number = 0;
    template<class State>
    void Merge(State& state) {
      static_assert(sizeof(state.gamepad) == sizeof(bytes));
      if (!number || std::memcmp(&state.gamepad, bytes, sizeof(bytes)) != 0) {
        std::memcpy(bytes, &state.gamepad, sizeof(bytes));
        if (!++number) number = 1;
      }
      state.packet_number = number;
    }
  } packets[2];
  bool armed = false;
  bool active = false;
  bool pulse = false;
  uint64_t until = 0;
  uint32_t sequence = 0;

  bool Update(bool both, bool foreground, bool down, uint64_t now) {
    const bool ready = both && foreground;
    const bool fire = ready && armed && down && !pulse;
    armed = ready && !down;
    if (!both) active = false;
    if (fire) {
      active = true;
      until = now + 180;
    }
    const bool next = ready && (fire || (pulse && now < until));
    if (pulse != next) ++sequence;
    pulse = next;
    return fire;
  }

  template <class State>
  void Filter(State& state, uint16_t start) const {
    if (!active) state.gamepad = {};
    const uint16_t physical = state.gamepad.buttons;
    state.gamepad.buttons = uint16_t((physical & ~start) | (pulse ? start : 0));
    state.packet_number = uint32_t(state.packet_number) + sequence;
  }
};
}  // namespace rex::input
