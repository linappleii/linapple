// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "linapple/LinAppleCore_Controls.h"

struct ControlDeviceEntry {
  int slot;
  std::string peripheral_id;
  std::string display_name;
  uint32_t control_count;
};

// Enumerates every active peripheral across all slots (0..7) that exposes at
// least one declarative control. Keyed by (slot, peripheral_id) so Slot 0
// devices and multi-slot instances are addressed unambiguously.
auto controls_frontend_list_devices() -> std::vector<ControlDeviceEntry>;

auto controls_frontend_get_info(int slot, const char* peripheral_id,
                                uint32_t index, LinappleControlInfo* out)
    -> bool;

auto controls_frontend_get_value(int slot, const char* peripheral_id,
                                 uint32_t index, LinappleControlValue* out)
    -> bool;

auto controls_frontend_set_bool(int slot, const char* peripheral_id,
                                const char* key, bool value)
    -> LinappleControlsError;

auto controls_frontend_set_int(int slot, const char* peripheral_id,
                               const char* key, int32_t value)
    -> LinappleControlsError;

auto controls_frontend_set_enum(int slot, const char* peripheral_id,
                                const char* key, int32_t choice_index)
    -> LinappleControlsError;

auto controls_frontend_set_string(int slot, const char* peripheral_id,
                                  const char* key, LinappleControlType type,
                                  const char* value) -> LinappleControlsError;

auto controls_frontend_trigger_action(int slot, const char* peripheral_id,
                                      const char* key) -> LinappleControlsError;
