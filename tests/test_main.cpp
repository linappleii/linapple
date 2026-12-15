// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include "apple2/peripherals/Peripheral_Internal.h"
#include "core/CoreState.h"
#include "doctest.h"
#include "linapple/LinAppleCore.h"

TEST_CASE("Core: Emulation Speed Controls and Multipliers") {
  linapple_set_speed(emulation_speed_normal);
  CHECK(linapple_get_speed() == emulation_speed_normal);

  system_state.clks_per_frame = 17030;
  CHECK(linapple_get_frame_cycles() == 17030);

  // Increase speed (+2 per step)
  CHECK(linapple_speed_increase() == 12);
  CHECK(linapple_get_speed() == 12);
  CHECK(linapple_get_frame_cycles() == 20436);

  // Set speed to 2x (20)
  linapple_set_speed(20);
  CHECK(linapple_get_speed() == 20);
  CHECK(linapple_get_frame_cycles() == 34060);

  // Decrease speed (-1 per step)
  CHECK(linapple_speed_decrease() == 19);
  CHECK(linapple_get_speed() == 19);

  // Reset speed to normal (10)
  CHECK(linapple_speed_reset() == emulation_speed_normal);
  CHECK(linapple_get_speed() == emulation_speed_normal);
  CHECK(linapple_get_frame_cycles() == 17030);

  // Slow motion: speed 0 (0.5x)
  linapple_set_speed(0);
  CHECK(linapple_get_speed() == 0);
  CHECK(linapple_get_frame_cycles() == 8515);

  // Clamp at max
  linapple_set_speed(100);
  CHECK(linapple_get_speed() == emulation_speed_max);

  // Restore normal speed
  linapple_speed_reset();
}

TEST_CASE("Core: Turbo Mode Toggle") {
  linapple_set_turbo(false);
  CHECK(linapple_get_turbo() == false);

  CHECK(linapple_toggle_turbo() == true);
  CHECK(linapple_get_turbo() == true);

  CHECK(linapple_toggle_turbo() == false);
  CHECK(linapple_get_turbo() == false);

  linapple_set_turbo(true);
  CHECK(linapple_get_turbo() == true);
  linapple_set_turbo(false);
}

TEST_CASE("LinAppleCore: Extension matching bounds and edge cases") {
  // The lists come from the descriptors, so a build without a card answers
  // for the other card alone; the card decides which checks apply.
  const bool has_floppy =
      peripheral_find_internal("linapple.disk_II") != nullptr;
  const bool has_hd = peripheral_find_internal("linapple.harddisk") != nullptr;

  if (has_floppy) {
    CHECK(linapple_is_supported_disk_image("test.dsk") == true);
    CHECK(linapple_is_supported_disk_image("test.woz") == true);
  }
  if (has_hd) {
    CHECK(linapple_is_supported_disk_image("TEST.2MG") == true);
  }

  // Substrings / prefixes (must NOT trigger out-of-bounds reads or false match)
  CHECK(linapple_is_supported_disk_image("test.d") == false);
  CHECK(linapple_is_supported_disk_image("test.ds") == false);

  // Longer extensions
  CHECK(linapple_is_supported_disk_image("test.dski") == false);
  CHECK(linapple_is_supported_disk_image("test.toolongextension") == false);

  // Boundary edges
  CHECK(linapple_is_supported_disk_image("test.") == false);
  CHECK(linapple_is_supported_disk_image("test") == false);
  CHECK(linapple_is_supported_disk_image("") == false);
  CHECK(linapple_is_supported_disk_image(nullptr) == false);
}
