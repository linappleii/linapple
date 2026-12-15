// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI shared across C, C++, and foreign-
   language frontends. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Audio.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { linapple_frontend_abi_version = 1 };

typedef enum {
  linapple_ok = 0,
  linapple_err_error = -1,
  linapple_err_invalid_argument = -2,
  linapple_err_buffer_too_small = -3,
  linapple_err_not_found = -4,
  linapple_err_unsupported = -5,
  linapple_err_abi_mismatch = -6,
  linapple_err_io = -7,
  linapple_err_busy = -8,
} LinappleStatus;

/* Explicit read-only byte span coupling pointer and length across the ABI. */
typedef struct LinappleByteSpan {
  const uint8_t* data;
  size_t length;
} LinappleByteSpan;

/* Caller-owned writable string buffer. Functions taking a LinappleStringBuf
   always NUL-terminate when capacity > 0 and return
   linapple_err_buffer_too_small rather than silently truncating. */
typedef struct LinappleStringBuf {
  char* data;
  size_t capacity;
} LinappleStringBuf;

typedef enum {
  linapple_key_unknown = 0,
  linapple_key_return = 0x0D,
  linapple_key_escape = 0x1B,
  linapple_key_backspace = 0x08,
  linapple_key_tab = 0x09,
  linapple_key_space = 0x20,

  linapple_key_up = 0x100,
  linapple_key_down,
  linapple_key_left,
  linapple_key_right,
  linapple_key_pageup,
  linapple_key_pagedown,
  linapple_key_home,
  linapple_key_end,
  linapple_key_insert,
  linapple_key_delete,
  linapple_key_pause,
  linapple_key_scrolllock,
  linapple_key_capslock,
  linapple_key_print,

  linapple_key_f1 = 0x200,
  linapple_key_f2,
  linapple_key_f3,
  linapple_key_f4,
  linapple_key_f5,
  linapple_key_f6,
  linapple_key_f7,
  linapple_key_f8,
  linapple_key_f9,
  linapple_key_f10,
  linapple_key_f11,
  linapple_key_f12,

  linapple_key_kp_0 = 0x300,
  linapple_key_kp_1,
  linapple_key_kp_2,
  linapple_key_kp_3,
  linapple_key_kp_4,
  linapple_key_kp_5,
  linapple_key_kp_6,
  linapple_key_kp_7,
  linapple_key_kp_8,
  linapple_key_kp_9,
  linapple_key_kp_plus,
  linapple_key_kp_minus,
  linapple_key_kp_multiply,
  linapple_key_kp_divide,
  linapple_key_kp_enter,
  linapple_key_kp_period,

  linapple_key_lshift = 0x400,
  linapple_key_rshift,
  linapple_key_lctrl,
  linapple_key_rctrl,
  linapple_key_lalt,
  linapple_key_ralt,
  linapple_key_lgui,
  linapple_key_rgui,
  linapple_key_menu,
} LinAppleKey;

typedef enum {
  app_mode_logo = 0,
  app_mode_paused,
  app_mode_running,
  app_mode_debug,
  app_mode_stepping,
  app_mode_exit,
} AppMode;

/* Matches the core's machine type numbering without exposing internal
   headers. */
typedef enum {
  linapple_machine_apple2 = 0,
  linapple_machine_apple2_plus = 1,
  linapple_machine_apple2_jplus = 2,
  linapple_machine_clone_pravets82 = 3,
  linapple_machine_clone_pravets8m = 4,
  linapple_machine_clone_base64a = 5,
  linapple_machine_apple2e = 0x10,
  linapple_machine_apple2e_enhanced = 0x11,
  linapple_machine_clone_pravets8c = 0x12,
  linapple_machine_clone_tk3000e = 0x13,
} LinappleMachineType;

/* Matches the core's keyboard language numbering without exposing internal
   headers. */
typedef enum {
  linapple_lang_us = 1,
  linapple_lang_uk = 2,
  linapple_lang_fr = 3,
  linapple_lang_de = 4,
  linapple_lang_jp_roman = 5,
  linapple_lang_jp_kana = 6,
} LinappleLanguage;

typedef enum {
  linapple_program_ok = 0,
  linapple_program_not_a_program = 1,
  linapple_program_file_error = 2,
  linapple_program_invalid = 3,
} LinappleProgramLoadResult;

typedef enum {
  linapple_basic_line_explicit = 0,
  linapple_basic_line_positional = 1,
} LinappleBasicLineMode;

typedef enum {
  linapple_log_silent = 0,
  linapple_log_error = 1,
  linapple_log_warning = 2,
  linapple_log_info = 3,
  linapple_log_perf = 4,
  linapple_log_debug = 5,
} LinappleLogLevel;

/* Each capability bit must agree with its callback pointer(s) in
   LinappleFrontendCallbacks or registration returns
   linapple_err_invalid_argument. linapple_frontend_cap_audio requires all
   three audio callbacks (on_audio_channels, on_audio_source_register,
   on_audio_source_unregister) to be non-NULL when set, and all three NULL when
   clear. */
typedef enum {
  linapple_frontend_cap_none = 0x00,
  linapple_frontend_cap_video = 0x01,
  linapple_frontend_cap_audio = 0x02,
  linapple_frontend_cap_title = 0x04,
  linapple_frontend_cap_log = 0x08,
  linapple_frontend_cap_status = 0x10,
} LinappleFrontendCap;

typedef enum {
  linapple_status_leds = 0x01,
  linapple_status_title = 0x02,
  linapple_status_drives = 0x04,
  linapple_status_debug_frame = 0x08,
} LinappleStatusRefreshReason;

/* Read-only view of a 32-bit XRGB8888 frame produced by the core. Valid only
   for the duration of the callback or until the matching release call. The
   video callbacks run with the frame lock held, so another thread's
   linapple_video_acquire_frame() waits until they return. frame_seq advances
   by one each time new pixels are produced and never otherwise. */
typedef struct LinappleFrameView {
  const uint32_t* pixels;
  uint64_t frame_seq;
  int32_t width;
  int32_t height;
  int32_t pitch_bytes;
  uint32_t reserved;
} LinappleFrameView;

/* Versioned frontend callback descriptor. Append-only; callers set abi_version
   to linapple_frontend_abi_version, struct_size to sizeof(*this), and set
   capabilities to the exact bitmask of populated callback members. A
   descriptor from an older header is read only up to its struct_size, which
   must end on a member, and the members past it count as NULL. on_log
   receives every line the core logs at the configured verbosity. */
typedef struct LinappleFrontendCallbacks {
  int abi_version;
  uint32_t struct_size;
  uint32_t capabilities;
  uint32_t reserved;
  void* ctx;

  void (*on_video_frame)(void* ctx, const LinappleFrameView* frame);
  void (*on_audio_channels)(void* ctx, const char* peripheral_id, int slot,
                            const float* const* channels, size_t num_channels,
                            size_t num_samples);
  void (*on_audio_source_register)(void* ctx, int slot,
                                   const char* peripheral_id,
                                   const LinappleAudioInfo* info);
  void (*on_audio_source_unregister)(void* ctx, int slot,
                                     const char* peripheral_id);
  void (*on_title_changed)(void* ctx, const char* title);
  void (*on_log)(void* ctx, int32_t level, const char* message);
  void (*on_status_refresh)(void* ctx, uint32_t reasons);
} LinappleFrontendCallbacks;

enum {
  emulation_speed_min = 0,
  emulation_speed_normal = 10,
  emulation_speed_max = 40,
};

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
