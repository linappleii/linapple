// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI snapshot/save-state interface. */

#include <stddef.h>

#include "linapple/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Atomically saves the full emulator state to path: a uniquely named file
   beside it is written, flushed to disk and renamed over it. On failure path
   and its directory are left as they were. */
LinappleStatus linapple_snapshot_save_file(const char* path);

/* Validates and loads emulator state from path. Accepts both current snapshots
   and legacy snapshots omitting the peripheral slot trailer. */
LinappleStatus linapple_snapshot_load_file(const char* path);

/* Two-pass in-memory snapshot save. When buffer is NULL, writes the required
   byte size to *size and returns linapple_ok. When *size is smaller than
   required, writes the required size to *size and returns
   linapple_err_buffer_too_small. */
LinappleStatus linapple_snapshot_save_mem(void* buffer, size_t* size);

/* Validates tag, version, and size of an in-memory snapshot and restores
   emulator state. */
LinappleStatus linapple_snapshot_load_mem(const void* buffer, size_t size);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
