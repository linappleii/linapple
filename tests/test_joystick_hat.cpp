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

auto with_hat(uint8_t hat) -> Position {
  Position p{stick_x, stick_y};
  joystick_hat_override(hat, pdl_min, pdl_max, &p.x, &p.y);
  return p;
}

}  // namespace

TEST_CASE("A centred d-pad leaves the stick where it is") {
  const Position p = with_hat(0);
  CHECK(p.x == stick_x);
  CHECK(p.y == stick_y);
}

TEST_CASE("Each d-pad direction moves its axis to full travel") {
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

TEST_CASE("Diagonals move both axes") {
  const Position up_left = with_hat(joystick_hat_up | joystick_hat_left);
  CHECK(up_left.x == pdl_min);
  CHECK(up_left.y == pdl_min);

  const Position down_right = with_hat(joystick_hat_down | joystick_hat_right);
  CHECK(down_right.x == pdl_max);
  CHECK(down_right.y == pdl_max);
}

TEST_CASE("A pad reporting both opposite directions gets left and up") {
  const Position p = with_hat(joystick_hat_left | joystick_hat_right |
                              joystick_hat_up | joystick_hat_down);
  CHECK(p.x == pdl_min);
  CHECK(p.y == pdl_min);
}
