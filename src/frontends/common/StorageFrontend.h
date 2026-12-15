// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "linapple/LinAppleCore.h"

constexpr const char* storage_disk_ii_id = "linapple.disk_II";
constexpr const char* storage_harddisk_id = "linapple.harddisk";
constexpr int storage_default_disk_slot = 6;

inline auto storage_frontend_disk_slot() -> int {
  const int slot = linapple_peripheral_slot_of(storage_disk_ii_id);
  return (slot > 0) ? slot : storage_default_disk_slot;
}

inline auto storage_frontend_led_code(const LinappleStorageUnitStatus& unit)
    -> uint8_t {
  if (unit.activity == linapple_storage_activity_write) {
    return 2;
  }
  if (unit.activity == linapple_storage_activity_read) {
    return 1;
  }
  if (unit.loaded != 0 && unit.write_protected != 0) {
    return 4;
  }
  return 0;
}

struct StorageControllerEntry {
  int slot;
  std::string peripheral_id;
  std::string controller_label;
  uint32_t unit_count;
  uint32_t capabilities;
  std::string supported_extensions;
};

// Enumerates every mounted peripheral across all slots (0..7) that implements
// the generic storage interface, keyed by (slot, peripheral_id).
auto storage_frontend_list_controllers() -> std::vector<StorageControllerEntry>;

auto storage_frontend_query_unit(int slot, const char* peripheral_id,
                                 uint8_t unit, LinappleStorageUnitStatus* out)
    -> bool;

auto storage_frontend_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected)
    -> LinappleStorageError;

auto storage_frontend_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> LinappleStorageError;

auto storage_frontend_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected)
    -> LinappleStorageError;

auto storage_frontend_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b)
    -> LinappleStorageError;

auto storage_frontend_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> LinappleStorageError;

auto storage_frontend_creatable_formats(int slot, const char* peripheral_id)
    -> std::vector<std::string>;
