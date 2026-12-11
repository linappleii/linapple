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
    if (peripheral_query_by_id(dev.slot, dev.id, PERIPHERAL_QUERY_STORAGE_INFO,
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

auto storage_frontend_query_unit(int slot, const char* peripheral_id,
                                 uint32_t unit_index,
                                 PeripheralStorageUnitStatus* out) -> bool {
  if (peripheral_id == nullptr || out == nullptr) {
    return false;
  }
  *out = PeripheralStorageUnitStatus{};
  out->unit_index = unit_index;
  size_t out_size = sizeof(*out);
  return peripheral_query_by_id(slot, peripheral_id,
                                PERIPHERAL_QUERY_STORAGE_UNIT, out,
                                &out_size) == peripheral_ok &&
         out_size == sizeof(*out);
}

auto storage_frontend_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected) -> bool {
  if (peripheral_id == nullptr || path == nullptr || path[0] == '\0' ||
      std::strlen(path) >= sizeof(PeripheralStorageMountCmd::path)) {
    return false;
  }
  PeripheralStorageMountCmd cmd{};
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  util_safe_strcpy(cmd.path, path, sizeof(cmd.path));
  if (peripheral_command_by_id(slot, peripheral_id,
                               PERIPHERAL_CMD_STORAGE_MOUNT, &cmd,
                               sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
}

auto storage_frontend_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> bool {
  if (peripheral_id == nullptr) {
    return false;
  }
  PeripheralStorageEjectCmd cmd{};
  cmd.unit = unit;
  if (peripheral_command_by_id(slot, peripheral_id,
                               PERIPHERAL_CMD_STORAGE_EJECT, &cmd,
                               sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
}

auto storage_frontend_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected) -> bool {
  if (peripheral_id == nullptr) {
    return false;
  }
  PeripheralStorageProtectCmd cmd{};
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  if (peripheral_command_by_id(slot, peripheral_id,
                               PERIPHERAL_CMD_STORAGE_SET_PROTECT, &cmd,
                               sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
}

auto storage_frontend_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b) -> bool {
  if (peripheral_id == nullptr) {
    return false;
  }
  PeripheralStorageSwapCmd cmd{};
  cmd.unit_a = unit_a;
  cmd.unit_b = unit_b;
  if (peripheral_command_by_id(slot, peripheral_id,
                               PERIPHERAL_CMD_STORAGE_SWAP_UNITS, &cmd,
                               sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
}

auto storage_frontend_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> bool {
  if (peripheral_id == nullptr || format_name == nullptr || path == nullptr ||
      format_name[0] == '\0' || path[0] == '\0' ||
      std::strlen(format_name) >=
          sizeof(PeripheralStorageCreateCmd::format_name) ||
      std::strlen(path) >= sizeof(PeripheralStorageCreateCmd::path)) {
    return false;
  }
  PeripheralStorageCreateCmd cmd{};
  util_safe_strcpy(cmd.format_name, format_name, sizeof(cmd.format_name));
  util_safe_strcpy(cmd.path, path, sizeof(cmd.path));
  if (peripheral_command_by_id(slot, peripheral_id,
                               PERIPHERAL_CMD_STORAGE_CREATE_IMAGE, &cmd,
                               sizeof(cmd)) != peripheral_ok) {
    return false;
  }
  linapple_peripheral_flush_commands();
  return true;
}

auto storage_frontend_creatable_formats(int slot, const char* peripheral_id)
    -> std::vector<std::string> {
  std::vector<std::string> formats;
  if (peripheral_id == nullptr) {
    return formats;
  }
  uint32_t count = 0;
  size_t count_size = sizeof(count);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_STORAGE_FORMAT_COUNT, &count,
                             &count_size) != peripheral_ok ||
      count_size != sizeof(count)) {
    return formats;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PeripheralStorageFormatInfo info{};
    info.index = i;
    size_t info_size = sizeof(info);
    if (peripheral_query_by_id(slot, peripheral_id,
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
