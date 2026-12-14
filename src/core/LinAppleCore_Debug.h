// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI integrated debugger interface. */

#include <stdbool.h>
#include <stdint.h>

#include "core/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_debug_text_rows = 48,
  linapple_debug_text_cols = 80,
};

/* Snapshot of the debugger's virtual 80x48 text screen with resolved 0x00RRGGBB
   foreground and background colors for terminal/TUI frontends. */
typedef struct LinappleDebugTextScreen {
  uint8_t cells[linapple_debug_text_rows][linapple_debug_text_cols];
  uint32_t fg_rgb[linapple_debug_text_rows][linapple_debug_text_cols];
  uint32_t bg_rgb[linapple_debug_text_rows][linapple_debug_text_cols];
} LinappleDebugTextScreen;

/* True when the binary was linked with the integrated debugger (false for
   stubbed/headless builds regardless of compile-time flags). */
bool linapple_debug_is_available(void);

/* Runtime enable/disable (e.g. --no-debugger). */
bool linapple_debug_is_enabled(void);
void linapple_debug_set_enabled(bool enabled);

void linapple_debug_enter(void);
void linapple_debug_exit(void);
void linapple_debug_break(void);
void linapple_debug_refresh(bool reinit_disasm);
bool linapple_debug_is_viewing_video(void);

/* Routes a LinAppleKey or printable ASCII character (32..126) to the debugger.
 */
void linapple_debug_send_key(int key);
void linapple_debug_clear_key_latch(void);
void linapple_debug_mouse_click(int32_t x, int32_t y);

/* Acquires a read-only 32-bit XRGB8888 copy of the debugger framebuffer. Every
   successful acquire must be paired with linapple_debug_release_frame() on the
   same thread. Nesting and foreign releases are refused as for the video
   frame, and holding this frame does not hold the video frame. */
LinappleStatus linapple_debug_acquire_frame(LinappleFrameView* out);
LinappleStatus linapple_debug_release_frame(void);

/* Copies the 80x48 debugger virtual text screen with resolved RGB colors. */
bool linapple_debug_read_text_screen(LinappleDebugTextScreen* out);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
