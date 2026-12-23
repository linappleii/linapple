// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI video and text-screen interface. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_video_width = 560,
  linapple_video_height = 384,
  linapple_text_rows = 24,
  linapple_text_cols = 80,
};

typedef enum {
  linapple_video_mono_custom = 0,
  linapple_video_color_standard = 1,
  linapple_video_color_text_optimized = 2,
  linapple_video_color_tvemu = 3,
  linapple_video_color_half_shift_dim = 4,
  linapple_video_mono_amber = 5,
  linapple_video_mono_green = 6,
  linapple_video_mono_white = 7,
  linapple_video_num_modes = 8,
} LinappleVideoMode;

typedef enum {
  linapple_video_standard_ntsc = 0,
  linapple_video_standard_pal = 1,
} LinappleVideoStandard;

/* Snapshot of the Apple II text screen for terminal/TUI and accessibility
   frontends. cells[row][col] holds raw Apple II screen-code bytes with page2,
   80STORE, and main/aux 80-column interleaving already resolved by the core.
   fg_rgb is the resolved 0x00RRGGBB foreground color for monochrome/text modes.
 */
typedef struct LinappleTextScreen {
  uint32_t fg_rgb;
  uint8_t is_text;
  uint8_t is_mixed;
  uint8_t is_80col;
  uint8_t alt_charset;
  uint8_t cursor_x;
  uint8_t cursor_y;
  uint8_t reserved[2];
  uint8_t cells[linapple_text_rows][linapple_text_cols];
} LinappleTextScreen;

LinappleVideoMode linapple_video_get_mode(void);
/* Takes a LinappleVideoMode value, as int32_t so a value outside the enum is
   refused rather than undefined. */
LinappleStatus linapple_video_set_mode(int32_t mode);
LinappleVideoMode linapple_video_cycle_mode(void);

LinappleVideoStandard linapple_video_get_standard(void);
/* Takes a LinappleVideoStandard value. The standard sets the 6502 clock
   (linapple_get_clock_hz) and the cycles in one frame with it. */
LinappleStatus linapple_video_set_standard(int32_t standard);
/* 6502 cycles in one video frame of the current standard, before the speed
   setting scales them (linapple_get_frame_cycles). A frontend paces frames
   at this many cycles of linapple_get_clock_hz. */
uint32_t linapple_video_get_cycles_per_frame(void);

uint32_t linapple_video_get_monochrome_rgb(void);
void linapple_video_set_monochrome_rgb(uint32_t rgb);

bool linapple_video_get_budget_mode(void);
void linapple_video_set_budget_mode(bool enabled);

bool linapple_video_get_show_leds(void);
void linapple_video_set_show_leds(bool enabled);

void linapple_video_redraw(void);
void linapple_video_display_logo(void);
void linapple_video_benchmark(void);

/* Frame-ready signaling and internally locked read-only framebuffer view.
   Every successful linapple_video_acquire_frame() must be paired with
   linapple_video_release_frame() on the same thread. A nested acquire returns
   linapple_err_busy, and a release by a thread holding nothing returns
   linapple_err_invalid_argument. */
bool linapple_video_is_frame_ready(void);
void linapple_video_set_frame_ready(bool ready);
LinappleStatus linapple_video_acquire_frame(LinappleFrameView* out);
/* The same frame without the drive LED panel, for a background a frontend
   draws its own UI over. It takes the same lock as
   linapple_video_acquire_frame, under the same rules, and is released with
   linapple_video_release_frame. */
LinappleStatus linapple_video_acquire_frame_without_overlay(
    LinappleFrameView* out);
LinappleStatus linapple_video_release_frame(void);

typedef struct LinappleVideoSwitches {
  uint8_t is_text;
  uint8_t is_mixed;
  uint8_t is_hires;
  uint8_t is_dhires;
  uint8_t is_80col;
  uint8_t is_page2;
  uint8_t alt_charset;
  uint8_t reserved;
} LinappleVideoSwitches;

/* Copies the current Apple II text page state into out. Returns false if out
   is NULL. */
bool linapple_video_read_text_screen(LinappleTextScreen* out);

/* Copies the current Apple II video soft-switch state into out. Returns false
   if out is NULL. */
bool linapple_video_get_switches(LinappleVideoSwitches* out);

/* Updates the optional on-screen drive LED overlay (0=off, 1=read, 2=write,
   3=protected). show_frames > 0 refreshes the overlay visibility timer. */
void linapple_video_set_status_leds(uint8_t fdd1_led, uint8_t fdd2_led,
                                    uint8_t hdd_led, int show_frames);
int linapple_video_get_status_cycle(void);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
