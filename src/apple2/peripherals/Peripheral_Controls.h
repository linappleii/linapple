// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 generic Declarative Controls & Config Schema
   peripheral interface shared between peripheral cards and frontends. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  peripheral_controls_abi_version = 1,
  peripheral_control_key_max = 32,
  peripheral_control_label_max = 48,
  peripheral_control_desc_max = 128,
  peripheral_control_max_choices = 16,
  peripheral_control_choice_max = 32,
  peripheral_control_text_max = 256,
};

/* Generic query IDs in PERIPHERAL_SUBSYSTEM_GENERIC (0x00000000). */
enum {
  PERIPHERAL_QUERY_CONTROLS_COUNT = 0x00000030,
  PERIPHERAL_QUERY_CONTROL_INFO = 0x00000031,
  PERIPHERAL_QUERY_CONTROL_VALUE = 0x00000032,
};

/* Generic command IDs in PERIPHERAL_SUBSYSTEM_GENERIC (0x00000000). For these
   IDs a card's command() returns a ControlsError, not a PeripheralStatus. */
enum {
  PERIPHERAL_CMD_CONTROL_SET = 0x00000030,
};

typedef enum {
  controls_err_none = 0,
  controls_err_unknown_key = 1,
  controls_err_type_mismatch = 2,
  controls_err_out_of_range = 3,
  controls_err_read_only = 4,
  controls_err_invalid_argument = 5,
} ControlsError;

typedef enum {
  control_type_bool = 0,
  control_type_int_range = 1,
  control_type_enum = 2,
  control_type_string = 3,
  control_type_action = 4,
  control_type_status = 5,
} ControlType;

typedef enum {
  control_flag_none = 0x00,
  control_flag_live = 0x01,
  control_flag_requires_reset = 0x02,
  control_flag_read_only = 0x04,
} ControlFlag;

/* Indexed query: caller sets index before invoking peripheral_query_by_id. */
typedef struct PeripheralControlInfo {
  uint32_t index;
  int32_t abi_version;
  uint32_t type;
  uint32_t flags;
  int32_t int_min;
  int32_t int_max;
  int32_t int_default;
  uint32_t choice_count;
  char key[peripheral_control_key_max];
  char label[peripheral_control_label_max];
  char description[peripheral_control_desc_max];
  char choices[peripheral_control_max_choices][peripheral_control_choice_max];
} PeripheralControlInfo;

/* Indexed query: caller sets index before invoking peripheral_query_by_id. */
typedef struct PeripheralControlValue {
  uint32_t index;
  uint32_t type;
  int32_t int_value;
  uint32_t reserved;
  char text_value[peripheral_control_text_max];
} PeripheralControlValue;

/* Command payload for PERIPHERAL_CMD_CONTROL_SET (fits within 512 bytes).
   Caller identifies the control by stable key and supplies the expected
   ControlType so mismatches are rejected cleanly. */
typedef struct PeripheralControlSetCmd {
  char key[peripheral_control_key_max];
  uint32_t type;
  int32_t int_value;
  char text_value[peripheral_control_text_max];
} PeripheralControlSetCmd;

static inline const char* controls_error_message(ControlsError err) {
  switch (err) {
    case controls_err_none:
      return "OK";
    case controls_err_unknown_key:
      return "Unknown control";
    case controls_err_type_mismatch:
      return "Wrong value type for control";
    case controls_err_out_of_range:
      return "Value out of range";
    case controls_err_read_only:
      return "Control is read-only";
    case controls_err_invalid_argument:
      return "Invalid argument";
    default:
      return "Unknown controls error";
  }
}

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
