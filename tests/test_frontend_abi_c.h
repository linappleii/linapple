// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: C99/C++ bridge header for pure-C99 Frontend ABI tests. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/LinAppleCore.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FrontendAbiTitleCapture {
  int call_count;
  char last_title[128];
} FrontendAbiTitleCapture;

typedef struct FrontendAbiLogCapture {
  int call_count;
  PeripheralLogLevel last_level;
  char last_message[1024];
} FrontendAbiLogCapture;

enum { frontend_abi_audio_event_capacity = 32 };

typedef struct FrontendAbiAudioEvent {
  int slot;
  bool has_id;
  char id[64];
} FrontendAbiAudioEvent;

typedef struct FrontendAbiAudioEventLog {
  int count;
  FrontendAbiAudioEvent events[frontend_abi_audio_event_capacity];
} FrontendAbiAudioEventLog;

typedef struct FrontendAbiAudioSources {
  FrontendAbiAudioEventLog registered;
  FrontendAbiAudioEventLog unregistered;
} FrontendAbiAudioSources;

typedef void (*FrontendAbiAudioChannels)(void* ctx, const char* peripheral_id,
                                         int slot, const float* const* channels,
                                         size_t num_channels,
                                         size_t num_samples);

int frontend_abi_c_runtime_version(void);
int frontend_abi_c_header_version(void);

LinappleStatus frontend_abi_c_register_bad_version(void);
LinappleStatus frontend_abi_c_register_size_zero(void);
LinappleStatus frontend_abi_c_register_size_too_small(void);
LinappleStatus frontend_abi_c_register_size_too_large(void);
LinappleStatus frontend_abi_c_register_unknown_cap(void);
LinappleStatus frontend_abi_c_register_title_cap_without_cb(void);
LinappleStatus frontend_abi_c_register_title_cb_without_cap(void);
LinappleStatus frontend_abi_c_register_audio_cap_missing_one_cb(void);
LinappleStatus frontend_abi_c_register_audio_cb_without_cap(void);
LinappleStatus frontend_abi_c_register_empty_descriptor(void);
LinappleStatus frontend_abi_c_register_title_cb(
    FrontendAbiTitleCapture* capture);
LinappleStatus frontend_abi_c_register_video_cb(
    void* ctx,
    void (*on_video_frame)(void* ctx, const LinappleFrameView* frame));
LinappleStatus frontend_abi_c_register_sized_title_cb(
    uint32_t struct_size, uint32_t capabilities,
    FrontendAbiTitleCapture* capture);
LinappleStatus frontend_abi_c_register_log_cb(FrontendAbiLogCapture* capture);
LinappleStatus frontend_abi_c_register_audio_cb(
    void* ctx, FrontendAbiAudioChannels on_audio_channels);
LinappleStatus frontend_abi_c_register_audio_sources(
    FrontendAbiAudioSources* sources);
LinappleStatus frontend_abi_c_clear_callbacks(void);

void frontend_abi_c_trigger_title(const char* title);

LinappleMachineType frontend_abi_c_get_machine(void);
LinappleStatus frontend_abi_c_set_machine(int raw_type);
LinappleLanguage frontend_abi_c_get_language(void);
LinappleStatus frontend_abi_c_set_language(int raw_lang);

uint32_t frontend_abi_c_disk_cap_write(void);
uint32_t frontend_abi_c_disk_cap_create(void);

size_t frontend_abi_c_peripheral_count(void);
LinappleStatus frontend_abi_c_peripheral_get_info(size_t index,
                                                  LinapplePeripheralInfo* out);
LinappleStatus frontend_abi_c_peripheral_find_info(const char* name_or_id,
                                                   LinapplePeripheralInfo* out);
size_t frontend_abi_c_peripheral_active_count(void);
LinappleStatus frontend_abi_c_peripheral_get_active(
    size_t index, LinappleSlotDeviceInfo* out);
int frontend_abi_c_peripheral_slot_of(const char* peripheral_id);
bool frontend_abi_c_peripheral_present(int slot, const char* peripheral_id);
LinappleStatus frontend_abi_c_peripheral_get_slot_id(int slot, char* data,
                                                     size_t capacity,
                                                     size_t* required);
LinappleStatus frontend_abi_c_get_supported_disk_extensions(int slot,
                                                            char* data,
                                                            size_t capacity,
                                                            size_t* required);
bool frontend_abi_c_peripheral_poll_activity(int slot);
PeripheralSinkKind frontend_abi_c_sink_slot_kind(int slot);
bool frontend_abi_c_byte_sink_round_trip(void);

LinappleStatus frontend_abi_c_time_set_source(
    const LinappleTimeSourceConfig* config);
LinappleStatus frontend_abi_c_time_get_source(LinappleTimeSourceConfig* out);
bool frontend_abi_c_time_get_current(HostLocalTime* out);

LinappleStatus frontend_abi_c_snapshot_save_mem(void* buf, size_t* size);
LinappleStatus frontend_abi_c_snapshot_load_mem(const void* buf, size_t size);
LinappleStatus frontend_abi_c_snapshot_save_file(const char* path);
LinappleStatus frontend_abi_c_snapshot_load_file(const char* path);
LinappleStatus frontend_abi_c_set_custom_rom(const uint8_t* data, size_t size);
AppMode frontend_abi_c_get_mode(void);
LinappleStatus frontend_abi_c_set_mode(int raw_mode);

/* Video ABI */
LinappleVideoMode frontend_abi_c_video_get_mode(void);
LinappleStatus frontend_abi_c_video_set_mode(int raw_mode);
LinappleVideoMode frontend_abi_c_video_cycle_mode(void);
LinappleVideoStandard frontend_abi_c_video_get_standard(void);
LinappleStatus frontend_abi_c_video_set_standard(int raw_standard);
uint32_t frontend_abi_c_video_get_monochrome_rgb(void);
void frontend_abi_c_video_set_monochrome_rgb(uint32_t rgb);
bool frontend_abi_c_video_get_budget_mode(void);
void frontend_abi_c_video_set_budget_mode(bool enabled);
bool frontend_abi_c_video_get_show_leds(void);
void frontend_abi_c_video_set_show_leds(bool enabled);
bool frontend_abi_c_video_is_frame_ready(void);
void frontend_abi_c_video_set_frame_ready(bool ready);
LinappleStatus frontend_abi_c_video_acquire_frame(LinappleFrameView* out);
LinappleStatus frontend_abi_c_video_acquire_frame_without_overlay(
    LinappleFrameView* out);
LinappleStatus frontend_abi_c_video_release_frame(void);
bool frontend_abi_c_video_read_text_screen(LinappleTextScreen* out);

/* Debugger ABI */
bool frontend_abi_c_debug_is_available(void);
bool frontend_abi_c_debug_is_enabled(void);
void frontend_abi_c_debug_set_enabled(bool enabled);
LinappleStatus frontend_abi_c_debug_acquire_frame(LinappleFrameView* out);
LinappleStatus frontend_abi_c_debug_release_frame(void);
bool frontend_abi_c_debug_read_text_screen(LinappleDebugTextScreen* out);

/* Config ABI */
LinappleStatus frontend_abi_c_config_load(const char* path);
LinappleStatus frontend_abi_c_config_save(void);
LinappleStatus frontend_abi_c_config_get_string(const char* section,
                                                const char* key, char* data,
                                                size_t capacity,
                                                size_t* out_required);
LinappleStatus frontend_abi_c_config_set_string(const char* section,
                                                const char* key,
                                                const char* value);
LinappleStatus frontend_abi_c_config_get_int(const char* section,
                                             const char* key, int32_t* out);
LinappleStatus frontend_abi_c_config_set_int(const char* section,
                                             const char* key, int32_t value);
LinappleStatus frontend_abi_c_config_get_bool(const char* section,
                                              const char* key, bool* out);
LinappleStatus frontend_abi_c_config_set_bool(const char* section,
                                              const char* key, bool value);

double frontend_abi_c_get_clock_hz(void);
uint32_t frontend_abi_c_video_get_cycles_per_frame(void);
void frontend_abi_c_set_turbo(bool turbo);
bool frontend_abi_c_set_disk_turbo(bool enabled);
bool frontend_abi_c_is_full_speed(void);
uint32_t frontend_abi_c_run_frame(uint32_t cycles);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
