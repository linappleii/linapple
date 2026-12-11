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

namespace {

auto make_set_cmd(const char* key, ControlType type)
    -> PeripheralControlSetCmd {
  PeripheralControlSetCmd cmd{};
  if (key != nullptr) {
    std::snprintf(cmd.key, sizeof(cmd.key), "%s", key);
  }
  cmd.type = static_cast<uint32_t>(type);
  return cmd;
}

auto find_control_schema(int slot, const char* peripheral_id, const char* key,
                         PeripheralControlInfo* out) -> bool {
  if (peripheral_id == nullptr || key == nullptr || out == nullptr) {
    return false;
  }
  uint32_t count = 0;
  size_t sz = sizeof(count);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_CONTROLS_COUNT, &count,
                             &sz) != peripheral_ok ||
      sz != sizeof(count)) {
    return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PeripheralControlInfo info{};
    if (controls_frontend_get_info(slot, peripheral_id, i, &info) &&
        std::strcmp(info.key, key) == 0) {
      *out = info;
      return true;
    }
  }
  return false;
}

auto dispatch_set_cmd(int slot, const char* peripheral_id,
                      const PeripheralControlSetCmd& cmd) -> bool {
  if (peripheral_command_by_id(slot, peripheral_id, PERIPHERAL_CMD_CONTROL_SET,
                               &cmd, sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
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
    if (peripheral_query_by_id(dev.slot, dev.id,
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
  return peripheral_query_by_id(slot, peripheral_id,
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
  return peripheral_query_by_id(slot, peripheral_id,
                                PERIPHERAL_QUERY_CONTROL_VALUE, out,
                                &sz) == peripheral_ok &&
         sz == sizeof(*out);
}

auto controls_frontend_set_bool(int slot, const char* peripheral_id,
                                const char* key, bool value) -> bool {
  PeripheralControlInfo info{};
  if (!find_control_schema(slot, peripheral_id, key, &info) ||
      info.type != control_type_bool ||
      (info.flags & control_flag_read_only) != 0U) {
    return false;
  }
  PeripheralControlSetCmd cmd = make_set_cmd(key, control_type_bool);
  cmd.int_value = value ? 1 : 0;
  return dispatch_set_cmd(slot, peripheral_id, cmd);
}

auto controls_frontend_set_int(int slot, const char* peripheral_id,
                               const char* key, int32_t value) -> bool {
  PeripheralControlInfo info{};
  if (!find_control_schema(slot, peripheral_id, key, &info) ||
      info.type != control_type_int_range ||
      (info.flags & control_flag_read_only) != 0U || value < info.int_min ||
      value > info.int_max) {
    return false;
  }
  PeripheralControlSetCmd cmd = make_set_cmd(key, control_type_int_range);
  cmd.int_value = value;
  return dispatch_set_cmd(slot, peripheral_id, cmd);
}

auto controls_frontend_set_enum(int slot, const char* peripheral_id,
                                const char* key, int32_t choice_index) -> bool {
  PeripheralControlInfo info{};
  if (!find_control_schema(slot, peripheral_id, key, &info) ||
      info.type != control_type_enum ||
      (info.flags & control_flag_read_only) != 0U || choice_index < 0 ||
      static_cast<uint32_t>(choice_index) >= info.choice_count) {
    return false;
  }
  PeripheralControlSetCmd cmd = make_set_cmd(key, control_type_enum);
  cmd.int_value = choice_index;
  return dispatch_set_cmd(slot, peripheral_id, cmd);
}

auto controls_frontend_set_string(int slot, const char* peripheral_id,
                                  const char* key, ControlType type,
                                  const char* value) -> bool {
  if (value == nullptr || type != control_type_string ||
      std::strlen(value) >= sizeof(PeripheralControlSetCmd::text_value)) {
    return false;
  }
  PeripheralControlInfo info{};
  if (!find_control_schema(slot, peripheral_id, key, &info) ||
      info.type != static_cast<uint32_t>(type) ||
      (info.flags & control_flag_read_only) != 0U) {
    return false;
  }
  PeripheralControlSetCmd cmd = make_set_cmd(key, type);
  std::snprintf(cmd.text_value, sizeof(cmd.text_value), "%s", value);
  return dispatch_set_cmd(slot, peripheral_id, cmd);
}

auto controls_frontend_trigger_action(int slot, const char* peripheral_id,
                                      const char* key) -> bool {
  PeripheralControlInfo info{};
  if (!find_control_schema(slot, peripheral_id, key, &info) ||
      info.type != control_type_action ||
      (info.flags & control_flag_read_only) != 0U) {
    return false;
  }
  const PeripheralControlSetCmd cmd = make_set_cmd(key, control_type_action);
  return dispatch_set_cmd(slot, peripheral_id, cmd);
}
