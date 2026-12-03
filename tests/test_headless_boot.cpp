// SPDX-License-Identifier: GPL-2.0-only
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>

#include "HeadlessHarness.h"
#include "apple2/peripherals/Peripheral_Types.h"
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "apple2/Memory.h"
#include "apple2/Video.h"
#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/disk/DiskCommands.h"
#include "apple2/peripherals/disk/DiskError.h"
#include "core/LinAppleCore.h"
#include "doctest.h"
#include "test_fixtures.h"

namespace {
using TestConfig = TestFixtures::ScopedTestConfig;
}  // namespace

TEST_CASE("Headless: [HL-01] Boot from --d1") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  auto disk1 = TestFixtures::create_ephemeral("Master.dsk");
  harness.mount_disk(6, 0, disk1);

  DiskStatus status{};
  size_t size = sizeof(status);
  PeripheralStatus ps =
      peripheral_query(6, disk_query_status, &status, &size);

  REQUIRE(ps == peripheral_ok);
  CHECK(status.drive0_loaded == true);
  CHECK(status.drive0_last_error == disk_err_none);

  // The self-test screen also says "Apple //e" and its RAM patterns can put a
  // "]" in column 0, so only a row holding the prompt alone proves the boot.
  harness.boot();
  constexpr uint32_t prompt_frame_cap = 300;
  bool at_prompt = false;
  for (uint32_t frame = 0; frame < prompt_frame_cap && !at_prompt; ++frame) {
    harness.run_frames(1);
    for (int row = 0; row < 24; ++row) {
      if (harness.get_text_row(row) == "]") {
        at_prompt = true;
      }
    }
  }
  CHECK(at_prompt);
}

TEST_CASE("Headless: [HL-02] Both drives loaded") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  auto disk1 = TestFixtures::create_ephemeral("minimal.woz");
  auto disk2 = TestFixtures::create_ephemeral("minimal.dsk");
  harness.mount_disk(6, 0, disk1);
  harness.mount_disk(6, 1, disk2);

  DiskStatus status{};
  size_t size = sizeof(status);
  PeripheralStatus ps =
      peripheral_query(6, disk_query_status, &status, &size);

  REQUIRE(ps == peripheral_ok);
  CHECK(status.drive0_loaded == true);
  CHECK(status.drive1_loaded == true);
  CHECK(status.drive0_last_error == disk_err_none);
  CHECK(status.drive1_last_error == disk_err_none);
}

TEST_CASE("Headless: [HL-03] Unsupported file") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  // .txt is unsupported by disk drivers
  auto disk = TestFixtures::create_ephemeral("minimal.txt");
  harness.mount_disk(6, 0, disk);

  DiskStatus status{};
  size_t size = sizeof(status);
  PeripheralStatus ps =
      peripheral_query(6, disk_query_status, &status, &size);

  REQUIRE(ps == peripheral_ok);
  CHECK(status.drive0_loaded == false);
  CHECK(status.drive0_last_error == disk_err_unsupported_format);
}

TEST_CASE("Headless: [HL-04] Program loading") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  auto prog = TestFixtures::create_ephemeral("minimal.woz");
  int err = linapple_load_program(prog.c_str());
  CHECK(err != 0);

  DiskStatus status{};
  size_t size = sizeof(status);
  PeripheralStatus ps =
      peripheral_query(6, disk_query_status, &status, &size);
  REQUIRE(ps == peripheral_ok);
  CHECK(status.drive0_loaded == false);
}

TEST_CASE("Headless: [HL-05] Video worker thread wakeup and frame readiness") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  REQUIRE(video_init_worker() == true);

  frame_ready = false;
  video_refresh_screen(0, true);

  // Give worker thread a moment to wake up and process the refresh
  for (int i = 0; i < 50 && !frame_ready; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  CHECK(frame_ready == true);
}

TEST_CASE(
    "Headless: [HL-06] Text screen rendering produces golden visual output") {
  TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  uint8_t* text_page = get_mem_ptr(0x0400);
  REQUIRE(text_page != nullptr);

  // Clear text page 1 (0x0400 - 0x07FF) to Apple II normal space (0xA0)
  std::memset(text_page, 0xA0, 0x0400);

  // 1. Write "APPLE" in text screen memory (Row 0: 0x0400)
  text_page[0] = 0xC1;  // 'A' | 0x80
  text_page[1] = 0xD0;  // 'P' | 0x80
  text_page[2] = 0xD0;  // 'P' | 0x80
  text_page[3] = 0xCC;  // 'L' | 0x80
  text_page[4] = 0xC5;  // 'E' | 0x80

  // 2. Inspect decoded text screen row 0
  CHECK(harness.get_text_row(0) == "APPLE");

  // 3. Inspect rasterized output buffer against exact golden frame CRC32
  harness.assert_screen_matches(0x6467AC7E);
}

#ifdef ENABLE_PERIPHERAL_KEYBOARD
TEST_CASE(
    "Headless: [HL-07] Holding Return on CATALOG suppresses disk-turbo "
    "auto-repeat") {
  constexpr int disk_slot = 6;
  constexpr int text_rows = 24;
  constexpr int hold_frames = 6;
  constexpr uint32_t settle_frames = 20;

  const TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);

  const auto disk1 = TestFixtures::create_ephemeral("Master.dsk");
  harness.mount_disk(disk_slot, 0, disk1);

  HeadlessHarness::boot();
  constexpr uint32_t prompt_frame_cap = 300;
  bool at_prompt = false;
  for (uint32_t frame = 0; frame < prompt_frame_cap && !at_prompt; ++frame) {
    HeadlessHarness::run_frames(1);
    for (int row = 0; row < text_rows; ++row) {
      if (HeadlessHarness::get_text_row(row) == "]") {
        at_prompt = true;
      }
    }
  }
  REQUIRE(at_prompt);

  // Type CATALOG, then hold Return for 6 host frames (~100 ms, a typical human
  // keypress) with disk turbo enabled. Disk turbo must stay suppressed while
  // Return is held so the //e's cycle-based auto-repeat does not fire extra
  // prompts during disk I/O or motor spin-down.
  linapple_set_disk_turbo(true);
  HeadlessHarness::type_string("CATALOG", 1);
  linapple_set_key_state(linapple_key_return, true);
  bool saw_disk_active = false;
  for (int i = 0; i < hold_frames; ++i) {
    HeadlessHarness::run_frames(1);
    saw_disk_active = saw_disk_active || peripheral_is_any_active();
    CHECK(linapple_is_full_speed() == false);
  }
  REQUIRE(saw_disk_active == true);
  linapple_set_key_state(linapple_key_return, false);

  // Frame 1 drains the queued key release; frame 2 resumes disk turbo while
  // the Disk II motor is still active, and CATALOG finishes quickly.
  bool saw_turbo_resumed = false;
  for (uint32_t i = 0; i < settle_frames; ++i) {
    HeadlessHarness::run_frames(1);
    saw_turbo_resumed = saw_turbo_resumed || linapple_is_full_speed();
  }
  CHECK(saw_turbo_resumed == true);

  bool saw_volume = false;
  int bare_prompts = 0;
  for (int row = 0; row < text_rows; ++row) {
    const std::string line = HeadlessHarness::get_text_row(row);
    if (line == "DISK VOLUME 254") {
      saw_volume = true;
    }
    if (line == "]") {
      ++bare_prompts;
    }
  }
  CHECK(saw_volume == true);
  CHECK(bare_prompts == 1);
}

TEST_CASE("Headless: [HL-08] Disk turbo key-held suppression edge cases") {
  constexpr uint16_t io_disk_motor_on = 0xC0E9;
  constexpr uint32_t frame_cycles = 17030;
  constexpr uint32_t single_frame_ceiling = frame_cycles * 2;
  constexpr uint32_t host_key_a = 0x101;
  constexpr uint32_t host_key_b = 0x102;
  constexpr uint32_t host_key_invalid = 0x103;
  constexpr uint8_t invalid_apple_code = 0x80;

  const TestConfig config(TestConfig::disk_ii_only());
  HeadlessHarness harness(config);
  HeadlessHarness::boot();
  linapple_set_disk_turbo(true);
  linapple_set_turbo(false);
  linapple_set_speed(emulation_speed_normal);

  // Command Disk II motor ON so peripheral_is_any_active() stays true.
  io_map_dispatch(0, io_disk_motor_on, 0, 0, 0);
  REQUIRE(peripheral_is_any_active() == true);

  SUBCASE("Multiple keys held keep turbo suppressed until all are released") {
    linapple_set_key(host_key_a, 'A', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    linapple_set_key(host_key_b, 'B', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    // Releasing only A leaves B held, so turbo stays suppressed.
    linapple_set_key(host_key_a, 'A', false);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    // Releasing B drains on the next frame, then turbo resumes.
    linapple_set_key(host_key_b, 'B', false);
    linapple_run_frame(frame_cycles);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("Duplicate key-down is deduplicated") {
    linapple_set_key(host_key_a, 'A', true);
    linapple_set_key(host_key_a, 'A', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    linapple_set_key(host_key_a, 'A', false);
    linapple_run_frame(frame_cycles);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("Release pairs by host_key even when apple_code changes") {
    linapple_set_key(host_key_a, 'a', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    linapple_set_key(host_key_a, 'A', false);
    linapple_run_frame(frame_cycles);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("linapple_set_key_release_all resumes disk turbo") {
    linapple_set_key(host_key_a, 'A', true);
    linapple_set_key(host_key_b, 'B', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    linapple_set_key_release_all();
    linapple_run_frame(frame_cycles);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("Hard reset clears held keys") {
    linapple_set_key(host_key_a, 'A', true);
    CHECK(linapple_run_frame(frame_cycles) < single_frame_ceiling);
    CHECK(linapple_is_full_speed() == false);

    linapple_reset_hard();
    io_map_dispatch(0, io_disk_motor_on, 0, 0, 0);
    REQUIRE(peripheral_is_any_active() == true);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("Invalid apple_code above 0x7F does not suppress disk turbo") {
    linapple_set_key(host_key_invalid, invalid_apple_code, true);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }

  SUBCASE("Explicit user turbo is unaffected by held keys") {
    linapple_set_key(host_key_a, 'A', true);
    linapple_run_frame(frame_cycles);
    CHECK(linapple_is_full_speed() == false);

    linapple_set_turbo(true);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
    linapple_set_turbo(false);

    linapple_set_speed(emulation_speed_max);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
    linapple_set_speed(emulation_speed_normal);
  }

  SUBCASE("Releasing an unpressed key is a safe no-op") {
    linapple_set_key_state('X', false);
    CHECK(linapple_run_frame(frame_cycles) >= single_frame_ceiling);
    CHECK(linapple_is_full_speed() == true);
  }
}
#endif
