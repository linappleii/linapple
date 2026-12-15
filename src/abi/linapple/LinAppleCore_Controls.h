// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI generic peripheral controls interface.
 */

#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_control_key_max = 32,
  linapple_control_label_max = 48,
  linapple_control_desc_max = 128,
  linapple_control_max_choices = 16,
  linapple_control_choice_max = 32,
  linapple_control_text_max = 256,
};

typedef enum {
  linapple_controls_err_none = 0,
  linapple_controls_err_unknown_key = 1,
  linapple_controls_err_type_mismatch = 2,
  linapple_controls_err_out_of_range = 3,
  linapple_controls_err_read_only = 4,
  linapple_controls_err_invalid_argument = 5,
} LinappleControlsError;

typedef enum {
  linapple_control_type_bool = 0,
  linapple_control_type_int_range = 1,
  linapple_control_type_enum = 2,
  linapple_control_type_string = 3,
  linapple_control_type_action = 4,
  linapple_control_type_status = 5,
} LinappleControlType;

typedef enum {
  linapple_control_flag_none = 0x00,
  linapple_control_flag_live = 0x01,
  linapple_control_flag_requires_reset = 0x02,
  linapple_control_flag_read_only = 0x04,
} LinappleControlFlag;

typedef struct LinappleControlInfo {
  uint32_t index;
  uint32_t type;
  uint32_t flags;
  int32_t int_min;
  int32_t int_max;
  int32_t int_default;
  uint32_t choice_count;
  char key[linapple_control_key_max];
  char label[linapple_control_label_max];
  char description[linapple_control_desc_max];
  char choices[linapple_control_max_choices][linapple_control_choice_max];
} LinappleControlInfo;

typedef struct LinappleControlValue {
  uint32_t index;
  uint32_t type;
  int32_t int_value;
  uint32_t reserved;
  char text_value[linapple_control_text_max];
} LinappleControlValue;

LinappleStatus linapple_controls_count(int slot, const char* peripheral_id,
                                       uint32_t* out_count);
LinappleStatus linapple_controls_get_info(int slot, const char* peripheral_id,
                                          uint32_t index,
                                          LinappleControlInfo* out);
LinappleStatus linapple_controls_get_value(int slot, const char* peripheral_id,
                                           uint32_t index,
                                           LinappleControlValue* out);

/* Synchronous control mutation returning a LinappleControlsError code. */
int32_t linapple_controls_set(int slot, const char* peripheral_id,
                              const char* key, uint32_t type, int32_t int_value,
                              const char* text_value);

/* Human-readable message for a LinappleControlsError code. */
const char* linapple_controls_error_message(int32_t err);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
