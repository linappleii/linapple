// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include <cstdint>

#include "frontends/common/JoystickHat.h"

namespace {

constexpr int pdl_min = 0;
constexpr int pdl_max = 255;
constexpr int stick_x = 100;
constexpr int stick_y = 150;

struct Position {
  int x;
  int y;
};

auto with_hat(uint8_t hat, int axis_min = pdl_min, int axis_max = pdl_max)
    -> Position {
  Position p{stick_x, stick_y};
  joystick_hat_override(hat, axis_min, axis_max, p.x, p.y);
  return p;
}

}  // namespace

TEST_CASE("A Centred D-Pad Leaves the Stick Where It Is") {
  const Position p = with_hat(0);
  CHECK(p.x == stick_x);
  CHECK(p.y == stick_y);
}

TEST_CASE("Each D-Pad Direction Moves Its Axis to Full Travel") {
  const Position left = with_hat(joystick_hat_left);
  CHECK(left.x == pdl_min);
  CHECK(left.y == stick_y);

  const Position right = with_hat(joystick_hat_right);
  CHECK(right.x == pdl_max);
  CHECK(right.y == stick_y);

  const Position up = with_hat(joystick_hat_up);
  CHECK(up.x == stick_x);
  CHECK(up.y == pdl_min);

  const Position down = with_hat(joystick_hat_down);
  CHECK(down.x == stick_x);
  CHECK(down.y == pdl_max);
}

TEST_CASE("All Four Diagonals Move Both Axes") {
  const Position up_left = with_hat(joystick_hat_up | joystick_hat_left);
  CHECK(up_left.x == pdl_min);
  CHECK(up_left.y == pdl_min);

  const Position up_right = with_hat(joystick_hat_up | joystick_hat_right);
  CHECK(up_right.x == pdl_max);
  CHECK(up_right.y == pdl_min);

  const Position down_left = with_hat(joystick_hat_down | joystick_hat_left);
  CHECK(down_left.x == pdl_min);
  CHECK(down_left.y == pdl_max);

  const Position down_right = with_hat(joystick_hat_down | joystick_hat_right);
  CHECK(down_right.x == pdl_max);
  CHECK(down_right.y == pdl_max);
}

TEST_CASE(
    "Opposite Directions Together: Left and Up Win, the Other Axis Is Left "
    "Alone") {
  const Position left_right = with_hat(joystick_hat_left | joystick_hat_right);
  CHECK(left_right.x == pdl_min);
  CHECK(left_right.y == stick_y);

  const Position up_down = with_hat(joystick_hat_up | joystick_hat_down);
  CHECK(up_down.x == stick_x);
  CHECK(up_down.y == pdl_min);

  const Position all = with_hat(joystick_hat_left | joystick_hat_right |
                                joystick_hat_up | joystick_hat_down);
  CHECK(all.x == pdl_min);
  CHECK(all.y == pdl_min);
}

TEST_CASE("Bits Above the Four Directions Are Ignored") {
  constexpr uint8_t upper_bits = 0xF0;
  const Position none = with_hat(upper_bits);
  CHECK(none.x == stick_x);
  CHECK(none.y == stick_y);

  const Position left = with_hat(upper_bits | joystick_hat_left);
  CHECK(left.x == pdl_min);
  CHECK(left.y == stick_y);
}

TEST_CASE("Full Travel Is the Range Given, Not Only 0 to 255") {
  constexpr int range_min = -100;
  constexpr int range_max = 1000;
  const Position up_left =
      with_hat(joystick_hat_up | joystick_hat_left, range_min, range_max);
  CHECK(up_left.x == range_min);
  CHECK(up_left.y == range_min);

  const Position down_right =
      with_hat(joystick_hat_down | joystick_hat_right, range_min, range_max);
  CHECK(down_right.x == range_max);
  CHECK(down_right.y == range_max);
}
