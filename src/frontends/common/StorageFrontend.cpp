// SPDX-License-Identifier: GPL-2.0-only
#include "common/StorageFrontend.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "linapple/LinAppleCore.h"
#include "linapple/LinAppleCore_Peripheral.h"
#include "linapple/LinAppleCore_Storage.h"
#include "linapple/LinAppleCore_Types.h"

auto storage_frontend_list_controllers()
    -> std::vector<StorageControllerEntry> {
  std::vector<StorageControllerEntry> result;
  const size_t active_count = linapple_peripheral_active_count();
  for (size_t i = 0; i < active_count; ++i) {
    LinappleSlotDeviceInfo dev{};
    if (linapple_peripheral_get_active(i, &dev) != linapple_ok) {
      continue;
    }
    LinappleStorageInfo info{};
    if (linapple_storage_get_info(dev.slot, dev.id, &info) != linapple_ok) {
      continue;
    }
    StorageControllerEntry entry{};
    entry.slot = dev.slot;
    entry.peripheral_id = dev.id;
    entry.controller_label =
        info.controller_label[0] != '\0' ? info.controller_label : dev.name;
    entry.unit_count = info.unit_count;
    entry.capabilities = info.capabilities;
    entry.supported_extensions = info.supported_extensions;
    result.push_back(entry);
  }
  return result;
}

auto storage_frontend_query_unit(int slot, const char* peripheral_id,
                                 uint8_t unit, LinappleStorageUnitStatus* out)
    -> bool {
  return linapple_storage_query_unit(slot, peripheral_id, unit, out) ==
         linapple_ok;
}

auto storage_frontend_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected)
    -> LinappleStorageError {
  return static_cast<LinappleStorageError>(
      linapple_storage_mount(slot, peripheral_id, unit, path, write_protected));
}

auto storage_frontend_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> LinappleStorageError {
  return static_cast<LinappleStorageError>(
      linapple_storage_eject(slot, peripheral_id, unit));
}

auto storage_frontend_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected)
    -> LinappleStorageError {
  return static_cast<LinappleStorageError>(
      linapple_storage_set_protect(slot, peripheral_id, unit, write_protected));
}

auto storage_frontend_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b)
    -> LinappleStorageError {
  return static_cast<LinappleStorageError>(
      linapple_storage_swap_units(slot, peripheral_id, unit_a, unit_b));
}

auto storage_frontend_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> LinappleStorageError {
  return static_cast<LinappleStorageError>(
      linapple_storage_create_image(slot, peripheral_id, format_name, path));
}

auto storage_frontend_creatable_formats(int slot, const char* peripheral_id)
    -> std::vector<std::string> {
  std::vector<std::string> formats;
  uint32_t count = 0;
  if (linapple_storage_format_count(slot, peripheral_id, &count) !=
      linapple_ok) {
    return formats;
  }
  for (uint32_t i = 0; i < count; ++i) {
    LinappleStorageFormatInfo info{};
    if (linapple_storage_get_format(slot, peripheral_id, i, &info) ==
            linapple_ok &&
        (info.capabilities & linapple_storage_cap_create_blank) != 0 &&
        info.name[0] != '\0') {
      formats.emplace_back(info.name);
    }
  }
  return formats;
}
