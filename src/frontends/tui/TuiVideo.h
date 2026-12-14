// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>

#include "frontends/common/MouseFrontend.h"

enum TuiVideoMode : uint8_t {
  tui_render_smart = 0,
  tui_render_block = 1,
};

auto tui_video_initialize() -> void;
auto tui_video_shutdown() -> void;

auto tui_video_set_render_mode(TuiVideoMode mode) -> void;
auto tui_video_toggle_render_mode() -> void;
auto tui_video_get_render_mode() -> TuiVideoMode;

auto tui_video_render_frame(const uint32_t* pixels, int width, int height,
                            int pitch) -> void;

auto tui_video_on_resize() -> void;

// Where the last frame placed the Apple screen, in cells; the whole terminal
// until one has been drawn.
auto tui_video_picture_box() -> MousePictureRect;

auto tui_video_toggle_help() -> void;
auto tui_video_is_help_visible() -> bool;
auto tui_video_close_help() -> void;

auto tui_video_toggle_fullscreen() -> void;
auto tui_video_is_fullscreen() -> bool;

auto tui_video_save_screenshot() -> void;
