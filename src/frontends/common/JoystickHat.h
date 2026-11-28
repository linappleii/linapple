// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>

// A pad's d-pad is a hat: SDL reports it as a bit mask, the same in SDL 1.2,
// 2 and 3 (each backend checks that against its own SDL_HAT_* values).
constexpr uint8_t joystick_hat_up = 0x01;
constexpr uint8_t joystick_hat_right = 0x02;
constexpr uint8_t joystick_hat_down = 0x04;
constexpr uint8_t joystick_hat_left = 0x08;

// A pressed d-pad direction overrides that axis of the stick with full
// travel, as a digital stick would: many Apple II games only ask whether the
// stick is left or right of centre. An axis whose d-pad directions are both
// released keeps the stick's position. Left wins over right, and up over
// down, if a worn pad reports both.
inline auto joystick_hat_override(uint8_t hat, int axis_min, int axis_max,
                                  int* x, int* y) -> void {
  if ((hat & joystick_hat_left) != 0) {
    *x = axis_min;
  } else if ((hat & joystick_hat_right) != 0) {
    *x = axis_max;
  }
  if ((hat & joystick_hat_up) != 0) {
    *y = axis_min;
  } else if ((hat & joystick_hat_down) != 0) {
    *y = axis_max;
  }
}
