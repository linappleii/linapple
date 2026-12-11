// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Storage.h"

struct StorageControllerEntry {
  int slot;
  std::string peripheral_id;
  std::string controller_label;
  uint32_t unit_count;
  uint32_t capabilities;
  std::string supported_extensions;
};

// Enumerates every mounted peripheral across all slots (0..7) that implements
// the generic Peripheral_Storage.h interface, keyed by (slot, peripheral_id).
auto storage_frontend_list_controllers() -> std::vector<StorageControllerEntry>;

auto storage_frontend_query_unit(int slot, const char* peripheral_id,
                                 uint32_t unit_index,
                                 PeripheralStorageUnitStatus* out) -> bool;

auto storage_frontend_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected) -> bool;

auto storage_frontend_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> bool;

auto storage_frontend_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected) -> bool;

auto storage_frontend_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b) -> bool;

auto storage_frontend_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> bool;

auto storage_frontend_creatable_formats(int slot, const char* peripheral_id)
    -> std::vector<std::string>;
