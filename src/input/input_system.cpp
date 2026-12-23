/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <cmath>

#include <rex/dbg.h>
#include <rex/input/device_assignment.h>
#include <rex/input/flags.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/input/nop/nop_input_driver.h>
#include <rex/input/sdl/sdl_input_driver.h>
#include <rex/input/state_merge.h>
#include <rex/input/xinput/xinput_input_driver.h>
#include <rex/logging.h>
#include <rex/ui/virtual_key.h>
#include <rex/ui/window.h>
#include "../n1_vblank.h"
#include "device_refresh.h"
#include "n6_join.h"
#if REX_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

REXCVAR_DEFINE_STRING(input_backend, "sdl", "Input", "Input backend: sdl, xinput")
    .allowed({"sdl", "xinput"});

REXCVAR_DEFINE_BOOL(guide_button, false, "Input", "Enable guide button pass-through");
namespace rex::input {

InputSystem::InputSystem(rex::ui::Window* window) : window_(window) {
#if REX_PLATFORM_WIN32
  if (n1_vblank::Enabled("FABLE_N6_F6")) {
    n6_join_ = std::make_unique<N6Join>();
    n6_join_->mixed = n1_vblank::Enabled("FABLE_N7_PADS");
    REXLOG_INFO("[n6-coop] P2 join on F6, physical P2 Start disabled");
  }
#endif
}

InputSystem::~InputSystem() = default;

X_STATUS InputSystem::Setup() {
  return X_STATUS_SUCCESS;
}

void InputSystem::Shutdown() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  // device_owners_ holds raw driver pointers.
  devices_.clear();
  device_owners_.clear();
  drivers_.clear();
}

void InputSystem::AddDriver(std::unique_ptr<InputDriver> driver) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  drivers_.push_back(std::move(driver));
}

void InputSystem::AttachWindow(rex::ui::Window* window) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  window_ = window;
  for (auto& driver : drivers_) {
    driver->OnWindowAvailable(window);
  }
}

void InputSystem::SetActiveCallback(std::function<bool()> callback) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (auto& driver : drivers_) {
    driver->set_is_active_callback(callback);
  }
}

void InputSystem::SetDeviceAssignment(std::unique_ptr<DeviceAssignment> assignment) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  assignment_ = std::move(assignment);
  if (assignment_) {
    assignment_->OnDevicesChanged(devices_);
  }
}

void InputSystem::RefreshDevices() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  refresh_devices_.clear();
  refresh_owners_.clear();
  for (auto& driver : drivers_) {
    const size_t start = refresh_devices_.size();
    driver->EnumerateDevices(refresh_devices_);
    refresh_owners_.reserve(refresh_devices_.size());
    for (size_t i = start; i < refresh_devices_.size(); ++i) {
      refresh_owners_.push_back(driver.get());
    }
  }

  const detail::RefreshResult result = detail::AssignDeviceOrdinals(
      devices_, refresh_devices_, refresh_fresh_, refresh_order_);
  if (result.removed) {
    for (const auto& old : devices_) {
      if (std::none_of(refresh_devices_.begin(), refresh_devices_.end(),
                       [&](const DeviceInfo& d) { return d.id == old.id; })) {
        active_devices_.Forget(old.id);
      }
    }
  }

  if (!result.needs_rebuild) {
    // Same devices in the same sorted order: refresh metadata in place (driver
    // names can arrive late) and leave the sorted list untouched.
    for (size_t i = 0; i < refresh_devices_.size(); ++i) {
      DeviceInfo& dst = devices_[i];
      const DeviceInfo& src = refresh_devices_[i];
      if (dst.name != src.name) dst.name = src.name;
      if (dst.guid != src.guid) dst.guid = src.guid;
      dst.synthetic = src.synthetic;
      device_owners_[i] = refresh_owners_[i];
    }
  } else {
    devices_.clear();
    device_owners_.clear();
    for (size_t i : refresh_order_) {
      devices_.push_back(std::move(refresh_devices_[i]));
      device_owners_.push_back(refresh_owners_[i]);
    }
  }

  if (result.membership_changed && assignment_) {
    assignment_->OnDevicesChanged(devices_);
    if (n6_join_) {
      // Keyboard routing can change the enumerated set while P2 is
      // already in game. Only a genuinely empty P2 route disconnects it.
      n6_join_->Update(n6_join_->mixed && n6_join_->active, false, false, 0);
      REXLOG_INFO("[n6-coop] gamepads={}", std::count_if(devices_.begin(), devices_.end(),
                  [](const DeviceInfo& device) { return !device.synthetic; }));
    }
  }
}

InputDriver* InputSystem::DriverForDevice(DeviceId id) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (size_t i = 0; i < devices_.size(); i++) {
    if (devices_[i].id == id) {
      return device_owners_[i];
    }
  }
  return nullptr;
}

const DeviceInfo* InputSystem::DeviceInfoFor(DeviceId id) const {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  for (const auto& device : devices_) {
    if (device.id == id) {
      return &device;
    }
  }
  return nullptr;
}

X_RESULT InputSystem::GetCapabilities(uint32_t user_index, uint32_t flags,
                                      X_INPUT_CAPABILITIES* out_caps) {
  SCOPE_profile_cpu_f("hid");
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (!out_caps || !assignment_) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  RefreshDevices();
  query_ids_.clear();
  assignment_->DevicesForUser(user_index, query_ids_);
  if (query_ids_.empty()) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Prefer the pad in hand, so button glyphs follow it rather than whichever
  // device enumerated first.
  DeviceId chosen = active_devices_.Active(user_index);
  if (std::find(query_ids_.begin(), query_ids_.end(), chosen) == query_ids_.end()) {
    chosen = query_ids_.front();
  }

  auto* driver = DriverForDevice(chosen);
  if (!driver) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  return driver->GetDeviceCapabilities(chosen, flags, out_caps);
}

X_RESULT InputSystem::GetState(uint32_t user_index, X_INPUT_STATE* out_state) {
  SCOPE_profile_cpu_f("hid");
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (!assignment_) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  RefreshDevices();
  query_ids_.clear();
  assignment_->DevicesForUser(user_index, query_ids_);

  X_INPUT_STATE merged = {};
  bool any = false;
  for (DeviceId id : query_ids_) {
    auto* driver = DriverForDevice(id);
    if (!driver) {
      continue;
    }
    X_INPUT_STATE state = {};
    if (driver->GetDeviceState(id, &state) != X_ERROR_SUCCESS) {
      continue;
    }
    active_devices_.Observe(user_index, id, state.gamepad);
    if (!any) {
      merged = state;
      any = true;
    } else {
      MergeInto(merged, state);
    }
  }

#if REX_PLATFORM_WIN32
  if (user_index == 1 && n6_join_ && out_state) {
    // N7's assignment policy verifies P1 and P2 separately. A keyboard
    // slot and a combined keyboard/pad slot are valid join sources too.
    const auto* second = any && query_ids_.size() == 1 ? DeviceInfoFor(query_ids_.front()) : nullptr;
    const bool ready = n6_join_->mixed ? any :
        (second && !second->synthetic && second->ordinal == 1 &&
         std::any_of(devices_.begin(), devices_.end(),
                     [](const DeviceInfo& d) { return !d.synthetic && d.ordinal == 0; }));
    HWND foreground = ready ? ::GetForegroundWindow() : nullptr;
    HWND game = window_ ? static_cast<HWND>(window_->GetNativeWindowHandle()) : nullptr;
    DWORD pid = 0;
    if (foreground) ::GetWindowThreadProcessId(foreground, &pid);
    const bool focused = ready && pid == ::GetCurrentProcessId() &&
        (!game || foreground == ::GetAncestor(game, GA_ROOT));
    const bool down = focused && (::GetAsyncKeyState(VK_F6) & 0x8000);
    if (n6_join_->Update(ready, focused, down, ::GetTickCount64())) {
      REXLOG_INFO("[n6-coop] F6 -> guest P2 join pulse");
    }
    if (any) n6_join_->Filter(merged, X_INPUT_GAMEPAD_START);
  }
#endif
  if (!any) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (out_state) {
    if (user_index < 2 && n6_join_ && n6_join_->mixed)
      n6_join_->packets[user_index].Merge(merged);
    *out_state = merged;
  }
  return X_ERROR_SUCCESS;
}

bool InputSystem::ActiveDeviceIsSynthetic(uint32_t user_index) const {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  const DeviceInfo* info = DeviceInfoFor(active_devices_.Active(user_index));
  return info != nullptr && info->synthetic;
}

X_RESULT InputSystem::SetState(uint32_t user_index, X_INPUT_VIBRATION* vibration) {
  SCOPE_profile_cpu_f("hid");
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (!assignment_) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  RefreshDevices();
  query_ids_.clear();
  assignment_->DevicesForUser(user_index, query_ids_);

  // Every pad on this user belongs to the same player, so all of them buzz.
  // Only pads decide the result: synthetic devices accept any vibration and
  // would otherwise report success for a pad that never rumbled.
  bool any_pad = false;
  bool any_synthetic = false;
  bool pad_rumbled = false;
  X_RESULT pad_error = X_ERROR_DEVICE_NOT_CONNECTED;
  for (DeviceId id : query_ids_) {
    auto* driver = DriverForDevice(id);
    const DeviceInfo* info = DeviceInfoFor(id);
    if (!driver || !info) {
      continue;
    }
    X_RESULT result = driver->SetDeviceVibration(id, vibration);
    if (info->synthetic) {
      any_synthetic = true;
      continue;
    }
    any_pad = true;
    if (result == X_ERROR_SUCCESS) {
      pad_rumbled = true;
    } else {
      pad_error = result;
    }
  }
  if (any_pad) {
    return pad_rumbled ? X_ERROR_SUCCESS : pad_error;
  }
  return any_synthetic ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
}

X_RESULT InputSystem::GetKeystroke(uint32_t user_index, uint32_t flags,
                                   X_INPUT_KEYSTROKE* out_keystroke) {
  SCOPE_profile_cpu_f("hid");
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if (!assignment_) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  RefreshDevices();
  query_ids_.clear();
  assignment_->DevicesForUser(user_index, query_ids_);

  bool any_connected = false;
  for (DeviceId id : query_ids_) {
    auto* driver = DriverForDevice(id);
    if (!driver) {
      continue;
    }
    X_RESULT result = driver->GetDeviceKeystroke(id, flags, out_keystroke);
    if (result == X_ERROR_SUCCESS) {
      if (user_index == 1 && n6_join_ &&
          (!n6_join_->active || uint16_t(out_keystroke->virtual_key) ==
              static_cast<uint16_t>(ui::VirtualKey::kXInputPadStart))) {
        return X_ERROR_EMPTY;
      }
      out_keystroke->user_index = static_cast<uint8_t>(user_index);
      return result;
    }
    if (result != X_ERROR_DEVICE_NOT_CONNECTED) {
      any_connected = true;
    }
  }
  return any_connected ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
}

std::unique_ptr<InputSystem> CreateDefaultInputSystem(bool tool_mode) {
  auto input = std::make_unique<InputSystem>(nullptr);

  if (!tool_mode) {
#if REX_PLATFORM_WIN32
    if (REXCVAR_GET(input_backend) == "xinput") {
      auto xinput_driver = std::make_unique<xinput::XinputInputDriver>(nullptr, 0);
      if (xinput_driver->Setup() == X_STATUS_SUCCESS) {
        input->AddDriver(std::move(xinput_driver));
      }
    }
#endif

    if (REXCVAR_GET(input_backend) == "sdl") {
      auto sdl_driver = std::make_unique<sdl::SDLInputDriver>(nullptr, 0);
      if (sdl_driver->Setup() == X_STATUS_SUCCESS) {
        input->AddDriver(std::move(sdl_driver));
      }
    }

    // MnK driver (keyboard/mouse -> controller emulation)
    auto mnk_driver = std::make_unique<mnk::MnkInputDriver>(nullptr, 0);
    if (mnk_driver->Setup() == X_STATUS_SUCCESS) {
      input->AddDriver(std::move(mnk_driver));
    }
  }

  // NOP driver (primary in tool mode, fallback otherwise)
  uint8_t nop_index = tool_mode ? 0 : 1;
  input->AddDriver(std::make_unique<nop::NopInputDriver>(nullptr, nop_index));
  input->SetDeviceAssignment(std::make_unique<SlotAssignment>());
  return input;
}

}  // namespace rex::input
