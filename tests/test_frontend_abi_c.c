/* SPDX-License-Identifier: GPL-2.0-only */
/* Pure C99 compile and behavior gate for the LinApple Frontend ABI and all
   public peripheral command/error headers. */

#include "test_frontend_abi_c.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "apple2/peripherals/Peripheral_Audio.h"
#include "apple2/peripherals/Peripheral_Controls.h"     /* IWYU pragma: keep */
#include "apple2/peripherals/Peripheral_Storage.h"      /* IWYU pragma: keep */
#include "apple2/peripherals/Peripheral_Subsystems.h"   /* IWYU pragma: keep */
#include "apple2/peripherals/Peripheral_Types.h"        /* IWYU pragma: keep */
#include "apple2/peripherals/clock/ClockCardCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/disk/DiskCommands.h"
#include "apple2/peripherals/disk/DiskError.h" /* IWYU pragma: keep */
#include "apple2/peripherals/harddisk/HarddiskCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/harddisk/HarddiskError.h" /* IWYU pragma: keep */
#include "apple2/peripherals/joystick/JoystickCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/keyboard/KeyboardCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/mockingboard/MockingboardCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/mouse/MouseCommands.h"     /* IWYU pragma: keep */
#include "apple2/peripherals/printer/PrinterCommands.h" /* IWYU pragma: keep */
#include "apple2/peripherals/super_serial_card/SuperSerialCommands.h" /* IWYU pragma: keep */
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Config.h"
#include "core/LinAppleCore_Peripheral.h"
#include "core/LinAppleCore_Snapshot.h"
#include "core/LinAppleCore_Types.h"

enum {
  test_bad_abi_offset = 99,
  test_peripheral_cmd_max_data = 512,
  test_junk_byte = 0xA5
};

typedef char storage_cmd_size_mount[sizeof(PeripheralStorageMountCmd) <=
                                            test_peripheral_cmd_max_data
                                        ? 1
                                        : -1];
typedef char storage_cmd_size_eject[sizeof(PeripheralStorageEjectCmd) <=
                                            test_peripheral_cmd_max_data
                                        ? 1
                                        : -1];
typedef char storage_cmd_size_protect[sizeof(PeripheralStorageProtectCmd) <=
                                              test_peripheral_cmd_max_data
                                          ? 1
                                          : -1];
typedef char storage_cmd_size_swap
    [sizeof(PeripheralStorageSwapCmd) <= test_peripheral_cmd_max_data ? 1 : -1];
typedef char storage_cmd_size_create[sizeof(PeripheralStorageCreateCmd) <=
                                             test_peripheral_cmd_max_data
                                         ? 1
                                         : -1];
typedef char control_cmd_size_set
    [sizeof(PeripheralControlSetCmd) <= test_peripheral_cmd_max_data ? 1 : -1];

static void test_on_title(void* ctx, const char* title) {
  FrontendAbiTitleCapture* cap = (FrontendAbiTitleCapture*)ctx;
  if (cap == NULL) {
    return;
  }
  cap->call_count += 1;
  if (title == NULL) {
    cap->last_title[0] = '\0';
    return;
  }
  strncpy(cap->last_title, title, sizeof(cap->last_title) - 1);
  cap->last_title[sizeof(cap->last_title) - 1] = '\0';
}

static void dummy_audio_channels(void* ctx, const char* peripheral_id, int slot,
                                 const float* const* channels,
                                 size_t num_channels, size_t num_samples) {
  (void)ctx;
  (void)peripheral_id;
  (void)slot;
  (void)channels;
  (void)num_channels;
  (void)num_samples;
}

static void dummy_audio_register(void* ctx, int slot, const char* peripheral_id,
                                 const PeripheralAudioInfo* info) {
  (void)ctx;
  (void)slot;
  (void)peripheral_id;
  (void)info;
}

static void dummy_audio_unregister(void* ctx, int slot,
                                   const char* peripheral_id) {
  (void)ctx;
  (void)slot;
  (void)peripheral_id;
}

static void test_on_log(void* ctx, PeripheralLogLevel level,
                        const char* message) {
  FrontendAbiLogCapture* cap = (FrontendAbiLogCapture*)ctx;
  cap->call_count += 1;
  cap->last_level = level;
  strncpy(cap->last_message, message, sizeof(cap->last_message) - 1);
  cap->last_message[sizeof(cap->last_message) - 1] = '\0';
}

static void log_audio_event(FrontendAbiAudioEventLog* log, int slot,
                            const char* peripheral_id) {
  if (log->count >= 0 && log->count < frontend_abi_audio_event_capacity) {
    FrontendAbiAudioEvent* event = &log->events[log->count];
    event->slot = slot;
    event->has_id = peripheral_id != NULL;
    event->id[0] = '\0';
    if (peripheral_id != NULL) {
      /* A byte loop rather than strncpy: GCC's fortified strncpy reports
         false out-of-bounds errors here under -fsanitize=thread. */
      size_t i = 0;
      for (; i + 1 < sizeof(event->id) && peripheral_id[i] != '\0'; ++i) {
        event->id[i] = peripheral_id[i];
      }
      event->id[i] = '\0';
    }
  }
  log->count += 1;
}

static void record_audio_register(void* ctx, int slot,
                                  const char* peripheral_id,
                                  const PeripheralAudioInfo* info) {
  (void)info;
  log_audio_event(&((FrontendAbiAudioSources*)ctx)->registered, slot,
                  peripheral_id);
}

static void record_audio_unregister(void* ctx, int slot,
                                    const char* peripheral_id) {
  log_audio_event(&((FrontendAbiAudioSources*)ctx)->unregistered, slot,
                  peripheral_id);
}

static LinappleFrontendCallbacks make_base_descriptor(void) {
  LinappleFrontendCallbacks cb;
  memset(&cb, 0, sizeof(cb));
  cb.abi_version = linapple_frontend_abi_version;
  cb.struct_size = (uint32_t)sizeof(LinappleFrontendCallbacks);
  cb.capabilities = linapple_frontend_cap_none;
  return cb;
}

int frontend_abi_c_runtime_version(void) { return linapple_abi_version(); }

int frontend_abi_c_header_version(void) {
  return linapple_frontend_abi_version;
}

LinappleStatus frontend_abi_c_register_bad_version(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.abi_version = linapple_frontend_abi_version + test_bad_abi_offset;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_size_zero(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.struct_size = 0;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_size_too_small(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.struct_size = (uint32_t)(sizeof(LinappleFrontendCallbacks) - 1);
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_size_too_large(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.struct_size = (uint32_t)(sizeof(LinappleFrontendCallbacks) + 1);
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_unknown_cap(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = 0x80000000U;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_title_cap_without_cb(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_title;
  cb.on_title_changed = NULL;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_title_cb_without_cap(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_none;
  cb.on_title_changed = test_on_title;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_audio_cap_missing_one_cb(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_audio;
  cb.on_audio_channels = dummy_audio_channels;
  cb.on_audio_source_register = dummy_audio_register;
  cb.on_audio_source_unregister = NULL;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_audio_cb_without_cap(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_none;
  cb.on_audio_channels = dummy_audio_channels;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_empty_descriptor(void) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_title_cb(
    FrontendAbiTitleCapture* capture) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_title;
  cb.ctx = capture;
  cb.on_title_changed = test_on_title;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_video_cb(
    void* ctx,
    void (*on_video_frame)(void* ctx, const LinappleFrameView* frame)) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_video;
  cb.ctx = ctx;
  cb.on_video_frame = on_video_frame;
  return linapple_register_frontend_callbacks(&cb);
}

/* A descriptor from an older header ends at struct_size. The rest of the
   buffer is filled with a non-NULL pattern, so a core that reads past the
   declared size sees junk pointers. */
LinappleStatus frontend_abi_c_register_sized_title_cb(
    uint32_t struct_size, uint32_t capabilities,
    FrontendAbiTitleCapture* capture) {
  union {
    LinappleFrontendCallbacks cb[2];
    unsigned char bytes[2 * sizeof(LinappleFrontendCallbacks)];
  } buffer;
  LinappleFrontendCallbacks full = make_base_descriptor();
  const size_t copied = struct_size < sizeof(full) ? struct_size : sizeof(full);
  full.struct_size = struct_size;
  full.capabilities = capabilities;
  full.ctx = capture;
  full.on_title_changed = test_on_title;
  memset(buffer.bytes, test_junk_byte, sizeof(buffer.bytes));
  memcpy(buffer.bytes, &full, copied);
  return linapple_register_frontend_callbacks(&buffer.cb[0]);
}

LinappleStatus frontend_abi_c_register_log_cb(FrontendAbiLogCapture* capture) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_log;
  cb.ctx = capture;
  cb.on_log = test_on_log;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_audio_cb(
    void* ctx, FrontendAbiAudioChannels on_audio_channels) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_audio;
  cb.ctx = ctx;
  cb.on_audio_channels = on_audio_channels;
  cb.on_audio_source_register = dummy_audio_register;
  cb.on_audio_source_unregister = dummy_audio_unregister;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_register_audio_sources(
    FrontendAbiAudioSources* sources) {
  LinappleFrontendCallbacks cb = make_base_descriptor();
  cb.capabilities = linapple_frontend_cap_audio;
  cb.ctx = sources;
  cb.on_audio_channels = dummy_audio_channels;
  cb.on_audio_source_register = record_audio_register;
  cb.on_audio_source_unregister = record_audio_unregister;
  return linapple_register_frontend_callbacks(&cb);
}

LinappleStatus frontend_abi_c_clear_callbacks(void) {
  return linapple_register_frontend_callbacks(NULL);
}

void frontend_abi_c_trigger_title(const char* title) {
  linapple_update_title(title);
}

LinappleMachineType frontend_abi_c_get_machine(void) {
  return linapple_get_machine_type();
}

LinappleStatus frontend_abi_c_set_machine(int raw_type) {
  return linapple_set_machine_type(raw_type);
}

LinappleLanguage frontend_abi_c_get_language(void) {
  return linapple_get_keyboard_language();
}

LinappleStatus frontend_abi_c_set_language(int raw_lang) {
  return linapple_set_keyboard_language(raw_lang);
}

uint32_t frontend_abi_c_disk_cap_write(void) {
  return (uint32_t)disk_format_cap_write;
}

uint32_t frontend_abi_c_disk_cap_create(void) {
  return (uint32_t)disk_format_cap_create;
}

size_t frontend_abi_c_peripheral_count(void) {
  return linapple_peripheral_count();
}

LinappleStatus frontend_abi_c_peripheral_get_info(size_t index,
                                                  LinapplePeripheralInfo* out) {
  return linapple_peripheral_get_info(index, out);
}

LinappleStatus frontend_abi_c_peripheral_find_info(
    const char* name_or_id, LinapplePeripheralInfo* out) {
  return linapple_peripheral_find_info(name_or_id, out);
}

size_t frontend_abi_c_peripheral_active_count(void) {
  return linapple_peripheral_active_count();
}

LinappleStatus frontend_abi_c_peripheral_get_active(
    size_t index, LinappleSlotDeviceInfo* out) {
  return linapple_peripheral_get_active(index, out);
}

int frontend_abi_c_peripheral_slot_of(const char* peripheral_id) {
  return linapple_peripheral_slot_of(peripheral_id);
}

bool frontend_abi_c_peripheral_present(int slot, const char* peripheral_id) {
  return linapple_peripheral_present(slot, peripheral_id);
}

LinappleStatus frontend_abi_c_peripheral_get_slot_id(int slot, char* data,
                                                     size_t capacity,
                                                     size_t* required) {
  LinappleStringBuf buf;
  buf.data = data;
  buf.capacity = capacity;
  return linapple_peripheral_get_slot_id(slot, buf, required);
}

LinappleStatus frontend_abi_c_get_supported_disk_extensions(int slot,
                                                            char* data,
                                                            size_t capacity,
                                                            size_t* required) {
  LinappleStringBuf buf;
  buf.data = data;
  buf.capacity = capacity;
  return linapple_get_supported_disk_extensions(slot, buf, required);
}

bool frontend_abi_c_peripheral_poll_activity(int slot) {
  return linapple_peripheral_poll_activity(slot);
}

PeripheralSinkKind frontend_abi_c_sink_slot_kind(int slot) {
  return linapple_sink_slot_kind(slot);
}

bool frontend_abi_c_byte_sink_round_trip(void) {
  static const ByteSink sink_a = {NULL, NULL, NULL, NULL,
                                  NULL, NULL, NULL, NULL};
  static const ByteSink sink_b = {NULL, NULL, NULL, NULL,
                                  NULL, NULL, NULL, NULL};
  int ctx_a = 1;
  int ctx_b = 2;
  ByteSinkBinding orig = linapple_set_byte_sink(&sink_a, &ctx_a);
  ByteSinkBinding prev_a = linapple_set_byte_sink(&sink_b, &ctx_b);
  ByteSinkBinding prev_b = linapple_set_byte_sink(NULL, NULL);
  linapple_set_byte_sink(orig.vtable, orig.ctx);
  return prev_a.vtable == &sink_a && prev_a.ctx == &ctx_a &&
         prev_b.vtable == &sink_b && prev_b.ctx == &ctx_b;
}

LinappleStatus frontend_abi_c_time_set_source(
    const LinappleTimeSourceConfig* config) {
  return linapple_time_set_source(config);
}

LinappleStatus frontend_abi_c_time_get_source(LinappleTimeSourceConfig* out) {
  return linapple_time_get_source(out);
}

bool frontend_abi_c_time_get_current(HostLocalTime* out) {
  return linapple_time_get_current(out);
}

LinappleStatus frontend_abi_c_snapshot_save_mem(void* buf, size_t* size) {
  return linapple_snapshot_save_mem(buf, size);
}

LinappleStatus frontend_abi_c_snapshot_load_mem(const void* buf, size_t size) {
  return linapple_snapshot_load_mem(buf, size);
}

LinappleStatus frontend_abi_c_snapshot_save_file(const char* path) {
  return linapple_snapshot_save_file(path);
}

LinappleStatus frontend_abi_c_snapshot_load_file(const char* path) {
  return linapple_snapshot_load_file(path);
}

LinappleStatus frontend_abi_c_set_custom_rom(const uint8_t* data, size_t size) {
  return linapple_set_custom_rom(data, size);
}

AppMode frontend_abi_c_get_mode(void) { return linapple_get_mode(); }

LinappleStatus frontend_abi_c_set_mode(int raw_mode) {
  return linapple_set_mode(raw_mode);
}

LinappleVideoMode frontend_abi_c_video_get_mode(void) {
  return linapple_video_get_mode();
}

LinappleStatus frontend_abi_c_video_set_mode(int raw_mode) {
  return linapple_video_set_mode(raw_mode);
}

LinappleVideoMode frontend_abi_c_video_cycle_mode(void) {
  return linapple_video_cycle_mode();
}

LinappleVideoStandard frontend_abi_c_video_get_standard(void) {
  return linapple_video_get_standard();
}

LinappleStatus frontend_abi_c_video_set_standard(int raw_standard) {
  return linapple_video_set_standard(raw_standard);
}

uint32_t frontend_abi_c_video_get_monochrome_rgb(void) {
  return linapple_video_get_monochrome_rgb();
}

void frontend_abi_c_video_set_monochrome_rgb(uint32_t rgb) {
  linapple_video_set_monochrome_rgb(rgb);
}

bool frontend_abi_c_video_get_budget_mode(void) {
  return linapple_video_get_budget_mode();
}

void frontend_abi_c_video_set_budget_mode(bool enabled) {
  linapple_video_set_budget_mode(enabled);
}

bool frontend_abi_c_video_get_show_leds(void) {
  return linapple_video_get_show_leds();
}

void frontend_abi_c_video_set_show_leds(bool enabled) {
  linapple_video_set_show_leds(enabled);
}

bool frontend_abi_c_video_is_frame_ready(void) {
  return linapple_video_is_frame_ready();
}

void frontend_abi_c_video_set_frame_ready(bool ready) {
  linapple_video_set_frame_ready(ready);
}

LinappleStatus frontend_abi_c_video_acquire_frame(LinappleFrameView* out) {
  return linapple_video_acquire_frame(out);
}

LinappleStatus frontend_abi_c_video_acquire_frame_without_overlay(
    LinappleFrameView* out) {
  return linapple_video_acquire_frame_without_overlay(out);
}

LinappleStatus frontend_abi_c_video_release_frame(void) {
  return linapple_video_release_frame();
}

bool frontend_abi_c_video_read_text_screen(LinappleTextScreen* out) {
  return linapple_video_read_text_screen(out);
}

bool frontend_abi_c_debug_is_available(void) {
  return linapple_debug_is_available();
}

bool frontend_abi_c_debug_is_enabled(void) {
  return linapple_debug_is_enabled();
}

void frontend_abi_c_debug_set_enabled(bool enabled) {
  linapple_debug_set_enabled(enabled);
}

LinappleStatus frontend_abi_c_debug_acquire_frame(LinappleFrameView* out) {
  return linapple_debug_acquire_frame(out);
}

LinappleStatus frontend_abi_c_debug_release_frame(void) {
  return linapple_debug_release_frame();
}

bool frontend_abi_c_debug_read_text_screen(LinappleDebugTextScreen* out) {
  return linapple_debug_read_text_screen(out);
}

LinappleStatus frontend_abi_c_config_load(const char* path) {
  return linapple_config_load(path);
}

LinappleStatus frontend_abi_c_config_save(void) {
  return linapple_config_save();
}

LinappleStatus frontend_abi_c_config_get_string(const char* section,
                                                const char* key, char* data,
                                                size_t capacity,
                                                size_t* out_required) {
  LinappleStringBuf buf;
  buf.data = data;
  buf.capacity = capacity;
  return linapple_config_get_string(section, key, buf, out_required);
}

LinappleStatus frontend_abi_c_config_set_string(const char* section,
                                                const char* key,
                                                const char* value) {
  return linapple_config_set_string(section, key, value);
}

LinappleStatus frontend_abi_c_config_get_int(const char* section,
                                             const char* key, int32_t* out) {
  return linapple_config_get_int(section, key, out);
}

LinappleStatus frontend_abi_c_config_set_int(const char* section,
                                             const char* key, int32_t value) {
  return linapple_config_set_int(section, key, value);
}

LinappleStatus frontend_abi_c_config_get_bool(const char* section,
                                              const char* key, bool* out) {
  return linapple_config_get_bool(section, key, out);
}

LinappleStatus frontend_abi_c_config_set_bool(const char* section,
                                              const char* key, bool value) {
  return linapple_config_set_bool(section, key, value);
}

double frontend_abi_c_get_clock_hz(void) { return linapple_get_clock_hz(); }

uint32_t frontend_abi_c_video_get_cycles_per_frame(void) {
  return linapple_video_get_cycles_per_frame();
}

void frontend_abi_c_set_turbo(bool turbo) { linapple_set_turbo(turbo); }

bool frontend_abi_c_set_disk_turbo(bool enabled) {
  return linapple_set_disk_turbo(enabled);
}

bool frontend_abi_c_is_full_speed(void) { return linapple_is_full_speed(); }

uint32_t frontend_abi_c_run_frame(uint32_t cycles) {
  return linapple_run_frame(cycles);
}
