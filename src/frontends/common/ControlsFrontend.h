// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Controls.h"

struct ControlDeviceEntry {
  int slot;
  std::string peripheral_id;
  std::string display_name;
  uint32_t control_count;
};

// Enumerates every active peripheral across all slots (0..7) that exposes at
// least one declarative control through Peripheral_Controls.h. Keyed by
// (slot, peripheral_id) so Slot 0 devices and multi-slot instances are
// addressed unambiguously.
auto controls_frontend_list_devices() -> std::vector<ControlDeviceEntry>;

auto controls_frontend_get_info(int slot, const char* peripheral_id,
                                uint32_t index, PeripheralControlInfo* out)
    -> bool;

auto controls_frontend_get_value(int slot, const char* peripheral_id,
                                 uint32_t index, PeripheralControlValue* out)
    -> bool;

// Each setter runs on the card before it returns and answers with the card's
// own ControlsError. A peripheral_id no card in the slot carries, or a key or
// text too long for the command, is controls_err_invalid_argument, and a card
// with no controls answers controls_err_unknown_key.
auto controls_frontend_set_bool(int slot, const char* peripheral_id,
                                const char* key, bool value) -> ControlsError;

auto controls_frontend_set_int(int slot, const char* peripheral_id,
                               const char* key, int32_t value) -> ControlsError;

auto controls_frontend_set_enum(int slot, const char* peripheral_id,
                                const char* key, int32_t choice_index)
    -> ControlsError;

auto controls_frontend_set_string(int slot, const char* peripheral_id,
                                  const char* key, ControlType type,
                                  const char* value) -> ControlsError;

auto controls_frontend_trigger_action(int slot, const char* peripheral_id,
                                      const char* key) -> ControlsError;
