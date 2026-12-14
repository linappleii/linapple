// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI configuration and host time-source
   interface. Scoped strictly to Core/Machine and Peripheral settings. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*LocalTimeProvider)(void* ctx, HostLocalTime* out);

/* Installs a custom host local-time callback (or NULL to restore default). */
void linapple_set_local_time_provider(LocalTimeProvider provider, void* ctx);

typedef enum {
  linapple_time_source_host = 0,  /* Live host wall-clock time */
  linapple_time_source_fixed = 1, /* Frozen UTC epoch + UTC offset */
  linapple_time_source_offset =
      2, /* Live host clock shifted by offset_seconds */
} LinappleTimeSourceMode;

typedef struct LinappleTimeSourceConfig {
  LinappleTimeSourceMode mode;
  int32_t utc_offset_seconds; /* Used by fixed mode (-43200..50400) */
  int64_t fixed_unix_seconds; /* Used by fixed mode */
  int64_t offset_seconds;     /* Used by offset mode */
} LinappleTimeSourceConfig;

/* Configures the host time source fed to all real-time clock peripherals. */
LinappleStatus linapple_time_set_source(const LinappleTimeSourceConfig* config);
LinappleStatus linapple_time_get_source(LinappleTimeSourceConfig* out);

/* Resolves the current time using the active time source or custom provider. */
bool linapple_time_get_current(HostLocalTime* out);

/* Core / Peripheral configuration accessors (scoped to emulator and hardware
   settings; frontend-shared and frontend-bespoke preferences belong to the
   frontend layer). */
LinappleStatus linapple_config_load(const char* path);
LinappleStatus linapple_config_save(void);
LinappleStatus linapple_config_set_path(const char* path);
LinappleStatus linapple_config_get_path(LinappleStringBuf out,
                                        size_t* out_required);
LinappleStatus linapple_config_get_string(const char* section, const char* key,
                                          LinappleStringBuf out,
                                          size_t* out_required);
LinappleStatus linapple_config_set_string(const char* section, const char* key,
                                          const char* value);
LinappleStatus linapple_config_get_int(const char* section, const char* key,
                                       int32_t* out);
LinappleStatus linapple_config_set_int(const char* section, const char* key,
                                       int32_t value);
LinappleStatus linapple_config_get_bool(const char* section, const char* key,
                                        bool* out);
LinappleStatus linapple_config_set_bool(const char* section, const char* key,
                                        bool value);

typedef void (*LinappleConfigEntryCallback)(void* ctx, const char* key,
                                            const char* value);
/* Invokes cb once for each key/value pair in section. Returns
   linapple_err_invalid_argument if section or cb is NULL, or
   linapple_err_not_found if section does not exist. */
LinappleStatus linapple_config_enum_section(const char* section,
                                            LinappleConfigEntryCallback cb,
                                            void* ctx);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
