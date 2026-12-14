// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 generic Media / Storage peripheral interface shared
   between storage cards and frontends. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  peripheral_storage_abi_version = 1,
  peripheral_storage_label_max = 32,
  peripheral_storage_ext_max = 128,
  peripheral_storage_name_max = 32,
  peripheral_storage_format_name_max = 64,
  peripheral_storage_mount_path_max = 504,
  peripheral_storage_create_path_max = 448,
  peripheral_storage_status_path_max = 512,
};

/* Generic query IDs in PERIPHERAL_SUBSYSTEM_GENERIC (0x00000000). */
enum {
  PERIPHERAL_QUERY_STORAGE_INFO = 0x00000020,
  PERIPHERAL_QUERY_STORAGE_UNIT = 0x00000021,
  PERIPHERAL_QUERY_STORAGE_FORMAT_COUNT = 0x00000022,
  PERIPHERAL_QUERY_STORAGE_FORMAT_INFO = 0x00000023,
};

/* Generic command IDs in PERIPHERAL_SUBSYSTEM_GENERIC (0x00000000). For these
   IDs a card's command() returns a StorageError, not a PeripheralStatus. */
enum {
  PERIPHERAL_CMD_STORAGE_MOUNT = 0x00000020,
  PERIPHERAL_CMD_STORAGE_EJECT = 0x00000021,
  PERIPHERAL_CMD_STORAGE_SET_PROTECT = 0x00000022,
  PERIPHERAL_CMD_STORAGE_SWAP_UNITS = 0x00000023,
  PERIPHERAL_CMD_STORAGE_CREATE_IMAGE = 0x00000024,
};

typedef enum {
  storage_cap_none = 0x00,
  storage_cap_removable = 0x01,
  storage_cap_write_protect = 0x02,
  storage_cap_swap_units = 0x04,
  storage_cap_create_blank = 0x08,
  storage_cap_directory = 0x10,
  storage_cap_transport = 0x20,
} StorageCap;

typedef enum {
  storage_activity_idle = 0,
  storage_activity_read = 1,
  storage_activity_write = 2,
} StorageActivity;

typedef enum {
  storage_err_none = 0,
  storage_err_not_found = 1,
  storage_err_unsupported_format = 2,
  storage_err_corrupt = 3,
  storage_err_write_protected = 4,
  storage_err_out_of_memory = 5,
  storage_err_io = 6,
  storage_err_invalid_argument = 7,
  storage_err_unsupported = 8,
} StorageError;

typedef struct PeripheralStorageInfo {
  int abi_version;
  uint32_t unit_count;
  uint32_t capabilities;
  uint32_t reserved;
  char controller_label[peripheral_storage_label_max];
  char supported_extensions[peripheral_storage_ext_max];
} PeripheralStorageInfo;

/* Indexed query: caller sets unit_index before invoking peripheral_query.
   activity_seq increments monotonically on storage I/O so multiple UI views
   can observe brief bursts without consuming a destructive latch. */
typedef struct PeripheralStorageUnitStatus {
  uint32_t unit_index;
  uint32_t activity_seq;
  int32_t last_error;
  uint8_t loaded;
  uint8_t write_protected;
  uint8_t activity;
  uint8_t reserved;
  char unit_label[peripheral_storage_label_max];
  char display_name[peripheral_storage_name_max];
  char full_path[peripheral_storage_status_path_max];
} PeripheralStorageUnitStatus;

/* Indexed query: caller sets index before invoking peripheral_query. */
typedef struct PeripheralStorageFormatInfo {
  uint32_t index;
  uint32_t capabilities;
  char name[peripheral_storage_format_name_max];
} PeripheralStorageFormatInfo;

/* All command payloads fit within PERIPHERAL_CMD_MAX_DATA (512 bytes). */
typedef struct PeripheralStorageMountCmd {
  uint8_t unit;
  uint8_t write_protected;
  uint8_t reserved[6];
  char path[peripheral_storage_mount_path_max];
} PeripheralStorageMountCmd;

typedef struct PeripheralStorageEjectCmd {
  uint8_t unit;
  uint8_t reserved[3];
} PeripheralStorageEjectCmd;

typedef struct PeripheralStorageProtectCmd {
  uint8_t unit;
  uint8_t write_protected;
  uint8_t reserved[2];
} PeripheralStorageProtectCmd;

typedef struct PeripheralStorageSwapCmd {
  uint8_t unit_a;
  uint8_t unit_b;
  uint8_t reserved[2];
} PeripheralStorageSwapCmd;

typedef struct PeripheralStorageCreateCmd {
  char format_name[peripheral_storage_format_name_max];
  char path[peripheral_storage_create_path_max];
} PeripheralStorageCreateCmd;

static inline const char* storage_error_message(StorageError err) {
  switch (err) {
    case storage_err_none:
      return "OK";
    case storage_err_not_found:
      return "Image file not found";
    case storage_err_unsupported_format:
      return "Unsupported image format";
    case storage_err_corrupt:
      return "Corrupt image file";
    case storage_err_write_protected:
      return "Image is write-protected";
    case storage_err_out_of_memory:
      return "Out of memory";
    case storage_err_io:
      return "I/O error";
    case storage_err_invalid_argument:
      return "Invalid argument";
    case storage_err_unsupported:
      return "Unsupported operation";
    default:
      return "Unknown storage error";
  }
}

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
