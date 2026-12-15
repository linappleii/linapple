// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "linapple/LinAppleCore.h"

struct AppConfig;

auto sys_init() -> int;
auto sys_shutdown() -> void;
auto session_init(AppConfig* config) -> int;
auto session_shutdown() -> void;

auto enter_message_loop() -> void;
auto sys_input() -> void;

auto ds_init() -> bool;
auto ds_shutdown() -> void;
auto single_step(bool is_reinit) -> void;
enum FrontendDrawFlags : int {
  draw_background = 1,
  draw_leds = 2,
  draw_title = 4,
  draw_button_drives = 8,
};

auto frame_refresh_status(int drawflags) -> void;
auto frontend_dispatch_key_event(uint32_t scancode, uint32_t keycode,
                                 uint32_t mod, bool is_down) -> void;
auto frontend_to_core_key(int key, uint32_t mod) -> LinAppleKey;
// In host mode the Apple's caps follows the host's lock state at each edge of
// the key and on focus gain; in emulated mode a press toggles the Apple's own.
auto keyboard_sync_host_caps(uint32_t mod) -> void;
auto keyboard_press_caps_lock(uint32_t mod) -> void;
// On focus loss the releases of whatever was held never arrive.
auto keyboard_release_host_modifiers() -> void;

constexpr int window_width = linapple_video_width;
constexpr int window_height = linapple_video_height;

inline auto frontend_get_app_title() -> std::string {
  std::array<char, 128> buf{};
  const LinappleStringBuf out{buf.data(), buf.size()};
  if (linapple_get_app_title(out, nullptr) == linapple_ok) {
    return {buf.data()};
  }
  return "LinApple";
}
