// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI umbrella header. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Audio.h"      /* IWYU pragma: export */
#include "linapple/LinAppleCore_Config.h"     /* IWYU pragma: export */
#include "linapple/LinAppleCore_Controls.h"   /* IWYU pragma: export */
#include "linapple/LinAppleCore_Debug.h"      /* IWYU pragma: export */
#include "linapple/LinAppleCore_Input.h"      /* IWYU pragma: export */
#include "linapple/LinAppleCore_Peripheral.h" /* IWYU pragma: export */
#include "linapple/LinAppleCore_Snapshot.h"   /* IWYU pragma: export */
#include "linapple/LinAppleCore_Storage.h"    /* IWYU pragma: export */
#include "linapple/LinAppleCore_Types.h"      /* IWYU pragma: export */
#include "linapple/LinAppleCore_Video.h"      /* IWYU pragma: export */

#ifdef __cplusplus
extern "C" {
#endif

int linapple_abi_version(void);

/* Registers a versioned frontend callback descriptor in place of the previous
   one. Passing NULL clears all descriptor callbacks. Either way it returns
   only once no callback of the previous descriptor is running, and none
   starts afterwards. Returns linapple_err_abi_mismatch on abi_version
   mismatch, or linapple_err_invalid_argument if struct_size is invalid or any
   capability bit disagrees with its callback pointer. */
LinappleStatus linapple_register_frontend_callbacks(
    const LinappleFrontendCallbacks* callbacks);

int linapple_init(void);
void linapple_register_peripherals(void);

/* A card wanted for this run only, by descriptor id, placed by the next
   linapple_init or linapple_register_peripherals after the configured slots:
   into a slot the configuration already gave it, else its default slot, else
   the highest free slot below that. linapple_requested_slot says where it
   landed, -1 for nowhere. */
void linapple_request_card_for_run(const char* id);
int linapple_requested_slot(void);
void linapple_shutdown(void);
void linapple_cpu_test(const char* test_file, uint16_t trap_addr);
uint32_t linapple_get_ticks(void);
int linapple_load_program(const char* path);
int linapple_insert_master_disk(void);
/* Starts or stops live BASIC file sync. line_mode takes a LinappleBasicLineMode
   value as int32_t so an invalid mode is rejected at the ABI boundary. */
LinappleStatus linapple_basic_sync_init(const char* file_path,
                                        int32_t line_mode);
void linapple_basic_sync_shutdown(void);
/* Copies the ';'-separated image extensions the card in slot can mount into
   out, or for a slot whose card mounts none, what any disk card could mount.
   When out_required is not NULL it stores the bytes needed, NUL included.
   Returns linapple_err_buffer_too_small if out is too small. */
LinappleStatus linapple_get_supported_disk_extensions(int slot,
                                                      LinappleStringBuf out,
                                                      size_t* out_required);
bool linapple_is_supported_disk_image(const char* path);
uint32_t linapple_run_frame(uint32_t cycles);
void linapple_reset_hard(void);
void linapple_reset_soft(void);

/* Replaces or clears the custom motherboard ROM image. Passing (NULL, 0)
   restores the built-in ROM for the active machine type. */
LinappleStatus linapple_set_custom_rom(const uint8_t* data, size_t size);

AppMode linapple_get_mode(void);
/* Takes an AppMode value. This and the other setters below take int32_t, not
   the enum, so a value outside the enum is refused instead of being undefined
   behaviour once the core loads it. app_mode_debug and app_mode_stepping are
   refused with linapple_err_invalid_argument: linapple_debug_enter reaches
   them. */
LinappleStatus linapple_set_mode(int32_t mode);

uint32_t linapple_get_speed(void);
void linapple_set_speed(uint32_t speed);
uint32_t linapple_speed_increase(void);
uint32_t linapple_speed_decrease(void);
uint32_t linapple_speed_reset(void);
uint32_t linapple_get_frame_cycles(void);

bool linapple_get_turbo(void);
void linapple_set_turbo(bool turbo);

/* Whether a spinning drive runs the machine at full speed; returns the
   previous setting. Disk turbo pauses while any matrix key is held so
   full-speed bursts cannot trip //e auto-repeat. */
bool linapple_set_disk_turbo(bool enabled);
bool linapple_toggle_turbo(void);
bool linapple_is_full_speed(void);
LinappleStatus linapple_get_app_title(LinappleStringBuf out,
                                      size_t* out_required);
double linapple_get_clock_hz(void);

LinappleMachineType linapple_get_machine_type(void);
/* Takes a LinappleMachineType value. */
LinappleStatus linapple_set_machine_type(int32_t type);
LinappleLanguage linapple_get_keyboard_language(void);
/* Takes a LinappleLanguage value. */
LinappleStatus linapple_set_keyboard_language(int32_t lang);

void linapple_update_title(const char* title);

void linapple_log_init(void);
void linapple_log_destroy(void);
/* Takes a LinappleLogLevel value as int32_t. */
LinappleStatus linapple_log_set_verbosity(int32_t level);
/* Emits a pre-formatted message at a LinappleLogLevel (error..debug). */
LinappleStatus linapple_log_write(int32_t level, const char* message);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
