// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/common/ControlsFrontend.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Controls.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Peripheral.h"
#include "core/LinAppleCore_Types.h"

namespace {

// A truncated key could name another control, so one that does not fit is
// refused instead of sent.
auto run_set_cmd(int slot, const char* peripheral_id, const char* key,
                 ControlType type, int32_t int_value, const char* text_value)
    -> ControlsError {
  PeripheralControlSetCmd cmd{};
  if (key == nullptr || std::strlen(key) >= sizeof(cmd.key) ||
      std::strlen(text_value) >= sizeof(cmd.text_value)) {
    return controls_err_invalid_argument;
  }
  std::snprintf(cmd.key, sizeof(cmd.key), "%s", key);
  std::snprintf(cmd.text_value, sizeof(cmd.text_value), "%s", text_value);
  cmd.type = static_cast<uint32_t>(type);
  cmd.int_value = int_value;
  int32_t result = 0;
  if (linapple_peripheral_command_sync(slot, peripheral_id,
                                       PERIPHERAL_CMD_CONTROL_SET, &cmd,
                                       sizeof(cmd), &result) != linapple_ok) {
    return controls_err_invalid_argument;
  }
  // A card without controls answers with a negative PeripheralStatus, which
  // is no ControlsError.
  if (result < controls_err_none || result > controls_err_invalid_argument) {
    return controls_err_unknown_key;
  }
  return static_cast<ControlsError>(result);
}

}  // namespace

auto controls_frontend_list_devices() -> std::vector<ControlDeviceEntry> {
  std::vector<ControlDeviceEntry> devices;
  const size_t active = linapple_peripheral_active_count();
  for (size_t i = 0; i < active; ++i) {
    LinappleSlotDeviceInfo dev{};
    if (linapple_peripheral_get_active(i, &dev) != linapple_ok) {
      continue;
    }
    uint32_t count = 0;
    size_t sz = sizeof(count);
    if (linapple_peripheral_query_by_id(dev.slot, dev.id,
                               PERIPHERAL_QUERY_CONTROLS_COUNT, &count,
                               &sz) != peripheral_ok ||
        sz != sizeof(count) || count == 0) {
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
                                uint32_t index, PeripheralControlInfo* out)
    -> bool {
  if (peripheral_id == nullptr || out == nullptr) {
    return false;
  }
  std::memset(out, 0, sizeof(*out));
  out->index = index;
  size_t sz = sizeof(*out);
  return linapple_peripheral_query_by_id(slot, peripheral_id,
                                PERIPHERAL_QUERY_CONTROL_INFO, out,
                                &sz) == peripheral_ok &&
         sz == sizeof(*out) &&
         out->abi_version == peripheral_controls_abi_version;
}

auto controls_frontend_get_value(int slot, const char* peripheral_id,
                                 uint32_t index, PeripheralControlValue* out)
    -> bool {
  if (peripheral_id == nullptr || out == nullptr) {
    return false;
  }
  std::memset(out, 0, sizeof(*out));
  out->index = index;
  size_t sz = sizeof(*out);
  return linapple_peripheral_query_by_id(slot, peripheral_id,
                                PERIPHERAL_QUERY_CONTROL_VALUE, out,
                                &sz) == peripheral_ok &&
         sz == sizeof(*out);
}

auto controls_frontend_set_bool(int slot, const char* peripheral_id,
                                const char* key, bool value) -> ControlsError {
  return run_set_cmd(slot, peripheral_id, key, control_type_bool, value ? 1 : 0,
                     "");
}

auto controls_frontend_set_int(int slot, const char* peripheral_id,
                               const char* key, int32_t value)
    -> ControlsError {
  return run_set_cmd(slot, peripheral_id, key, control_type_int_range, value,
                     "");
}

auto controls_frontend_set_enum(int slot, const char* peripheral_id,
                                const char* key, int32_t choice_index)
    -> ControlsError {
  return run_set_cmd(slot, peripheral_id, key, control_type_enum, choice_index,
                     "");
}

auto controls_frontend_set_string(int slot, const char* peripheral_id,
                                  const char* key, ControlType type,
                                  const char* value) -> ControlsError {
  if (value == nullptr) {
    return controls_err_invalid_argument;
  }
  return run_set_cmd(slot, peripheral_id, key, type, 0, value);
}

auto controls_frontend_trigger_action(int slot, const char* peripheral_id,
                                      const char* key) -> ControlsError {
  return run_set_cmd(slot, peripheral_id, key, control_type_action, 0, "");
}
