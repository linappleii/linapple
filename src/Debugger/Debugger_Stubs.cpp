// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstring>

#include "core/LinAppleCore_Debug.h"
#include "core/LinAppleCore_Types.h"
#include "frontends/common/VideoSurface.h"

// Dummy coordinates and configurations for
// linkers
using ColorRef = uint32_t;
enum DebugVirtualTextScreen {
  DEBUG_VIRTUAL_TEXT_WIDTH = 80,
  DEBUG_VIRTUAL_TEXT_HEIGHT = 48
};

VideoSurface* debug_screen = nullptr;
bool debugger_eat_key = false;

char debugger_virtual_text_screen[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                 [DEBUG_VIRTUAL_TEXT_WIDTH] = {};
ColorRef debugger_virtual_text_screen_fg[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                        [DEBUG_VIRTUAL_TEXT_WIDTH] = {};
ColorRef debugger_virtual_text_screen_bg[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                        [DEBUG_VIRTUAL_TEXT_WIDTH] = {};

auto debug_begin() -> void {}
auto debug_end() -> void {}
auto debug_destroy() -> void {}
auto debug_initialize() -> void {}
auto debug_display(bool) -> void {}
auto debugger_process_key(int) -> void {}
auto debugger_input_console_char(char) -> void {}
auto debugger_mouse_click(int, int) -> void {}
auto debug_get_video_mode(uint32_t*) -> bool { return false; }

auto linapple_debug_is_available() -> bool { return false; }

auto linapple_debug_acquire_frame(LinappleFrameView* out) -> LinappleStatus {
  if (out == nullptr) {
    return linapple_err_invalid_argument;
  }
  return linapple_err_unsupported;
}

auto linapple_debug_release_frame() -> LinappleStatus {
  return linapple_err_unsupported;
}

auto linapple_debug_read_text_screen(LinappleDebugTextScreen* out) -> bool {
  if (out == nullptr) {
    return false;
  }
  std::memset(out, 0, sizeof(*out));
  return false;
}
