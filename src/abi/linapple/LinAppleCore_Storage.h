// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI generic storage interface. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_storage_label_max = 32,
  linapple_storage_ext_max = 128,
  linapple_storage_name_max = 32,
  linapple_storage_format_name_max = 64,
  linapple_storage_status_path_max = 512,
};

typedef enum {
  linapple_storage_cap_none = 0x00,
  linapple_storage_cap_removable = 0x01,
  linapple_storage_cap_write_protect = 0x02,
  linapple_storage_cap_swap_units = 0x04,
  linapple_storage_cap_create_blank = 0x08,
  linapple_storage_cap_directory = 0x10,
  linapple_storage_cap_transport = 0x20,
} LinappleStorageCap;

typedef enum {
  linapple_storage_activity_idle = 0,
  linapple_storage_activity_read = 1,
  linapple_storage_activity_write = 2,
} LinappleStorageActivity;

typedef enum {
  linapple_storage_err_none = 0,
  linapple_storage_err_not_found = 1,
  linapple_storage_err_unsupported_format = 2,
  linapple_storage_err_corrupt = 3,
  linapple_storage_err_write_protected = 4,
  linapple_storage_err_out_of_memory = 5,
  linapple_storage_err_io = 6,
  linapple_storage_err_invalid_argument = 7,
  linapple_storage_err_unsupported = 8,
} LinappleStorageError;

typedef struct LinappleStorageInfo {
  uint32_t unit_count;
  uint32_t capabilities;
  char controller_label[linapple_storage_label_max];
  char supported_extensions[linapple_storage_ext_max];
} LinappleStorageInfo;

typedef struct LinappleStorageUnitStatus {
  uint32_t unit_index;
  uint32_t activity_seq;
  int32_t last_error;
  uint8_t loaded;
  uint8_t write_protected;
  uint8_t activity;
  uint8_t reserved;
  char unit_label[linapple_storage_label_max];
  char display_name[linapple_storage_name_max];
  char full_path[linapple_storage_status_path_max];
} LinappleStorageUnitStatus;

typedef struct LinappleStorageFormatInfo {
  uint32_t index;
  uint32_t capabilities;
  char name[linapple_storage_format_name_max];
} LinappleStorageFormatInfo;

/* Queries storage capabilities for the card peripheral_id in slot 0..7. */
LinappleStatus linapple_storage_get_info(int slot, const char* peripheral_id,
                                         LinappleStorageInfo* out);

/* Queries the status of drive unit on peripheral_id in slot 0..7. */
LinappleStatus linapple_storage_query_unit(int slot, const char* peripheral_id,
                                           uint8_t unit,
                                           LinappleStorageUnitStatus* out);

/* Synchronous storage operations returning a LinappleStorageError code. */
int32_t linapple_storage_mount(int slot, const char* peripheral_id,
                               uint8_t unit, const char* path,
                               bool write_protected);
int32_t linapple_storage_eject(int slot, const char* peripheral_id,
                               uint8_t unit);
int32_t linapple_storage_set_protect(int slot, const char* peripheral_id,
                                     uint8_t unit, bool write_protected);
int32_t linapple_storage_swap_units(int slot, const char* peripheral_id,
                                    uint8_t unit_a, uint8_t unit_b);
int32_t linapple_storage_create_image(int slot, const char* peripheral_id,
                                      const char* format_name,
                                      const char* path);

/* Enumerates blank-image formats creatable by peripheral_id in slot 0..7. */
LinappleStatus linapple_storage_format_count(int slot,
                                             const char* peripheral_id,
                                             uint32_t* out_count);
LinappleStatus linapple_storage_get_format(int slot, const char* peripheral_id,
                                           uint32_t index,
                                           LinappleStorageFormatInfo* out);

/* Human-readable message for a LinappleStorageError code. */
const char* linapple_storage_error_message(int32_t err);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
