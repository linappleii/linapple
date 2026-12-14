// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/common/StorageFrontend.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Storage.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Peripheral.h"
#include "core/LinAppleCore_Types.h"
#include "core/Util_Text.h"

auto storage_frontend_list_controllers()
    -> std::vector<StorageControllerEntry> {
  std::vector<StorageControllerEntry> result;
  const size_t active_count = linapple_peripheral_active_count();
  for (size_t i = 0; i < active_count; ++i) {
    LinappleSlotDeviceInfo dev{};
    if (linapple_peripheral_get_active(i, &dev) != linapple_ok) {
      continue;
    }
    PeripheralStorageInfo info{};
    size_t info_size = sizeof(info);
    if (linapple_peripheral_query_by_id(dev.slot, dev.id, PERIPHERAL_QUERY_STORAGE_INFO,
                               &info, &info_size) != peripheral_ok ||
        info_size != sizeof(info) ||
        info.abi_version != peripheral_storage_abi_version) {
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

namespace {

auto run_storage_command(int slot, const char* peripheral_id, uint32_t cmd_id,
                         const void* data, size_t size) -> StorageError {
  int32_t result = 0;
  if (linapple_peripheral_command_sync(slot, peripheral_id, cmd_id, data, size,
                                       &result) != linapple_ok) {
    return storage_err_invalid_argument;
  }
  // A card that does not speak the storage interface answers with a negative
  // PeripheralStatus, which is no StorageError.
  if (result < storage_err_none || result > storage_err_unsupported) {
    return storage_err_unsupported;
  }
  return static_cast<StorageError>(result);
}

// A truncated path would name some other file, so one that does not fit is
// refused instead of sent.
auto copy_fits(char* dest, size_t dest_size, const char* src) -> bool {
  if (src == nullptr || std::strlen(src) >= dest_size) {
    return false;
  }
  util_safe_strcpy(dest, src, dest_size);
  return true;
}

}  // namespace

auto storage_frontend_query_unit(int slot, const char* peripheral_id,
                                 uint8_t unit, PeripheralStorageUnitStatus* out)
    -> bool {
  if (peripheral_id == nullptr || out == nullptr) {
    return false;
  }
  *out = PeripheralStorageUnitStatus{};
  out->unit_index = unit;
  size_t out_size = sizeof(*out);
  return linapple_peripheral_query_by_id(slot, peripheral_id,
                                PERIPHERAL_QUERY_STORAGE_UNIT, out,
                                &out_size) == peripheral_ok &&
         out_size == sizeof(*out);
}

auto storage_frontend_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected)
    -> StorageError {
  PeripheralStorageMountCmd cmd{};
  if (!copy_fits(cmd.path, sizeof(cmd.path), path)) {
    return storage_err_invalid_argument;
  }
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  return run_storage_command(slot, peripheral_id, PERIPHERAL_CMD_STORAGE_MOUNT,
                             &cmd, sizeof(cmd));
}

auto storage_frontend_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> StorageError {
  PeripheralStorageEjectCmd cmd{};
  cmd.unit = unit;
  return run_storage_command(slot, peripheral_id, PERIPHERAL_CMD_STORAGE_EJECT,
                             &cmd, sizeof(cmd));
}

auto storage_frontend_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected)
    -> StorageError {
  PeripheralStorageProtectCmd cmd{};
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  return run_storage_command(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_SET_PROTECT, &cmd,
                             sizeof(cmd));
}

auto storage_frontend_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b)
    -> StorageError {
  PeripheralStorageSwapCmd cmd{};
  cmd.unit_a = unit_a;
  cmd.unit_b = unit_b;
  return run_storage_command(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_SWAP_UNITS, &cmd,
                             sizeof(cmd));
}

auto storage_frontend_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> StorageError {
  PeripheralStorageCreateCmd cmd{};
  if (!copy_fits(cmd.format_name, sizeof(cmd.format_name), format_name) ||
      !copy_fits(cmd.path, sizeof(cmd.path), path)) {
    return storage_err_invalid_argument;
  }
  return run_storage_command(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_CREATE_IMAGE, &cmd,
                             sizeof(cmd));
}

auto storage_frontend_creatable_formats(int slot, const char* peripheral_id)
    -> std::vector<std::string> {
  std::vector<std::string> formats;
  if (peripheral_id == nullptr) {
    return formats;
  }
  uint32_t count = 0;
  size_t count_size = sizeof(count);
  if (linapple_peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_STORAGE_FORMAT_COUNT, &count,
                             &count_size) != peripheral_ok ||
      count_size != sizeof(count)) {
    return formats;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PeripheralStorageFormatInfo info{};
    info.index = i;
    size_t info_size = sizeof(info);
    if (linapple_peripheral_query_by_id(slot, peripheral_id,
                               PERIPHERAL_QUERY_STORAGE_FORMAT_INFO, &info,
                               &info_size) == peripheral_ok &&
        info_size == sizeof(info) &&
        (info.capabilities & storage_cap_create_blank) != 0U &&
        info.name[0] != '\0') {
      formats.emplace_back(info.name);
    }
  }
  return formats;
}
