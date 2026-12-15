// SPDX-License-Identifier: GPL-2.0-only
#include "common/ControlsFrontend.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "linapple/LinAppleCore.h"
#include "linapple/LinAppleCore_Controls.h"
#include "linapple/LinAppleCore_Peripheral.h"
#include "linapple/LinAppleCore_Types.h"

auto controls_frontend_list_devices() -> std::vector<ControlDeviceEntry> {
  std::vector<ControlDeviceEntry> devices;
  const size_t active = linapple_peripheral_active_count();
  for (size_t i = 0; i < active; ++i) {
    LinappleSlotDeviceInfo dev{};
    if (linapple_peripheral_get_active(i, &dev) != linapple_ok) {
      continue;
    }
    uint32_t count = 0;
    if (linapple_controls_count(dev.slot, dev.id, &count) != linapple_ok ||
        count == 0) {
      continue;
    }
    ControlDeviceEntry entry{};
    entry.slot = dev.slot;
    entry.peripheral_id = dev.id;
    entry.display_name = dev.name[0] != '\0' ? dev.name : dev.id;
    entry.control_count = count;
    devices.push_back(entry);
  }
  return devices;
}

auto controls_frontend_get_info(int slot, const char* peripheral_id,
                                uint32_t index, LinappleControlInfo* out)
    -> bool {
  return linapple_controls_get_info(slot, peripheral_id, index, out) ==
         linapple_ok;
}

auto controls_frontend_get_value(int slot, const char* peripheral_id,
                                 uint32_t index, LinappleControlValue* out)
    -> bool {
  return linapple_controls_get_value(slot, peripheral_id, index, out) ==
         linapple_ok;
}

auto controls_frontend_set_bool(int slot, const char* peripheral_id,
                                const char* key, bool value)
    -> LinappleControlsError {
  return static_cast<LinappleControlsError>(linapple_controls_set(
      slot, peripheral_id, key, linapple_control_type_bool, value ? 1 : 0, ""));
}

auto controls_frontend_set_int(int slot, const char* peripheral_id,
                               const char* key, int32_t value)
    -> LinappleControlsError {
  return static_cast<LinappleControlsError>(linapple_controls_set(
      slot, peripheral_id, key, linapple_control_type_int_range, value, ""));
}

auto controls_frontend_set_enum(int slot, const char* peripheral_id,
                                const char* key, int32_t choice_index)
    -> LinappleControlsError {
  return static_cast<LinappleControlsError>(linapple_controls_set(
      slot, peripheral_id, key, linapple_control_type_enum, choice_index, ""));
}

auto controls_frontend_set_string(int slot, const char* peripheral_id,
                                  const char* key, LinappleControlType type,
                                  const char* value) -> LinappleControlsError {
  if (value == nullptr) {
    return linapple_controls_err_invalid_argument;
  }
  return static_cast<LinappleControlsError>(linapple_controls_set(
      slot, peripheral_id, key, static_cast<uint32_t>(type), 0, value));
}

auto controls_frontend_trigger_action(int slot, const char* peripheral_id,
                                      const char* key)
    -> LinappleControlsError {
  return static_cast<LinappleControlsError>(linapple_controls_set(
      slot, peripheral_id, key, linapple_control_type_action, 0, ""));
}
