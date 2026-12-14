// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI umbrella header. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/LinAppleCore_Audio.h"      /* IWYU pragma: export */
#include "core/LinAppleCore_Config.h"     /* IWYU pragma: export */
#include "core/LinAppleCore_Debug.h"      /* IWYU pragma: export */
#include "core/LinAppleCore_Input.h"      /* IWYU pragma: export */
#include "core/LinAppleCore_Peripheral.h" /* IWYU pragma: export */
#include "core/LinAppleCore_Snapshot.h"   /* IWYU pragma: export */
#include "core/LinAppleCore_Types.h"      /* IWYU pragma: export */
#include "core/LinAppleCore_Video.h"      /* IWYU pragma: export */

#ifdef __cplusplus
#include <array>

#include "apple2/Apple2Types.h" /* IWYU pragma: export */

constexpr size_t path_max_len = 260;
constexpr size_t ftp_user_pass_max_len = 512;

struct SystemState {
  AppMode mode;
  bool restart;
  bool fullscreen;
  uint32_t speed;
  uint32_t screen_width;
  uint32_t screen_height;
  bool reset_timing;
  std::array<char, path_max_len> program_dir;
  std::array<char, path_max_len> current_dir;
  std::array<char, path_max_len> hdd_dir;
  std::array<char, path_max_len> save_state_dir;
  std::array<char, path_max_len> ftp_local_dir;
  std::array<char, path_max_len> ftp_server;
  std::array<char, path_max_len> ftp_server_hdd;
  std::array<char, ftp_user_pass_max_len> ftp_user_pass;
  std::array<char, path_max_len> debugger_script;
  bool video_scanner_ntsc;
  uint32_t clks_per_frame;
  bool disable_debugger;
};

extern SystemState system_state;

constexpr const char* title_apple_2 = "Apple ][ Emulator";
constexpr const char* title_apple_2_plus = "Apple ][+ Emulator";
constexpr const char* title_apple_2e = "Apple //e Emulator";
constexpr const char* title_apple_2e_enhanced = "Enhanced Apple //e Emulator";
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
extern const char* app_title;
extern uint32_t emul_msec;
extern bool full_speed;
extern double current_clk_6502;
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
size_t linapple_get_supported_disk_extensions(int slot, char* out_buffer,
                                              size_t buffer_size);
bool linapple_is_supported_disk_image(const char* path);
void linapple_list_hardware(void);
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
   previous setting. A key held across a full-speed batch is held for a hundred
   frames, which a //e repeats. */
bool linapple_set_disk_turbo(bool enabled);
bool linapple_toggle_turbo(void);
bool linapple_is_full_speed(void);
const char* linapple_get_app_title(void);
double linapple_get_clock_hz(void);

LinappleMachineType linapple_get_machine_type(void);
/* Takes a LinappleMachineType value. */
LinappleStatus linapple_set_machine_type(int32_t type);
LinappleLanguage linapple_get_keyboard_language(void);
/* Takes a LinappleLanguage value. */
LinappleStatus linapple_set_keyboard_language(int32_t lang);

#ifdef __cplusplus
Apple2Type linapple_get_apple2_type(void);
void linapple_set_apple2_type(Apple2Type type);
Apple2Language linapple_get_language(void);
void linapple_set_language(Apple2Language lang);
#endif

#ifdef __cplusplus
void peripheral_manager_init(void);
void peripheral_manager_reset(void);
void peripheral_manager_shutdown(void);
void peripheral_manager_think(uint32_t cycles);

/* UINT64_MAX when no card asked to be woken; the pass wakes each due card
   once, in slot order, at every slice boundary. */
uint64_t peripheral_next_event_cycle(void);
void peripheral_service_events(uint64_t now);
void peripheral_manager_on_vblank(bool vblank);
bool peripheral_is_any_active(void);
#endif

/* NOLINTBEGIN(readability-redundant-declaration) */
/* Justification: Re-exported via Core Bridge for frontends without Peripheral.h
 */
PeripheralStatus peripheral_command(int slot, uint32_t cmd_id, const void* data,
                                    size_t size);
PeripheralStatus peripheral_query(int slot, uint32_t cmd_id, void* out,
                                  size_t* out_size);
PeripheralStatus peripheral_command_by_id(int slot, const char* peripheral_id,
                                          uint32_t cmd_id, const void* data,
                                          size_t size);
PeripheralStatus peripheral_query_by_id(int slot, const char* peripheral_id,
                                        uint32_t cmd_id, void* out,
                                        size_t* out_size);
/* NOLINTEND(readability-redundant-declaration) */

void linapple_update_title(const char* title);

const char* get_title_apple_2(void);
const char* get_title_apple_2_plus(void);
const char* get_title_apple_2e(void);
const char* get_title_apple_2e_enhanced(void);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
