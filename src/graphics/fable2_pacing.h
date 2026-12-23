#pragma once

namespace rex::graphics {

// This build is for Fable II. Its 30 Hz mode waits for every second
// guest retrace. Turning off presentation sync should not schedule a
// thousand guest interrupts per second when 30 Hz pacing was requested.
// Preserve the original behavior for other caps and unlocked gameplay.
constexpr bool UseFableGuestRefresh(bool guest_pacing, bool vsync, int frame_limit) {
  return guest_pacing && (vsync || frame_limit == 30);
}

}  // namespace rex::graphics
