// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Controls.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore.h"
#include "frontends/common/ControlsFrontend.h"

namespace {

struct ControlsTestSession {
  ControlsTestSession() {
    linapple_set_machine_type(linapple_machine_apple2e_enhanced);
    // Request ClockCard in an available slot so all 4 control cards are active.
    linapple_request_card_for_run("linapple.clock");
    linapple_init();
  }

  ControlsTestSession(const ControlsTestSession&) = delete;
  auto operator=(const ControlsTestSession&) -> ControlsTestSession& = delete;
  ControlsTestSession(ControlsTestSession&&) = delete;
  auto operator=(ControlsTestSession&&) -> ControlsTestSession& = delete;

  ~ControlsTestSession() { linapple_shutdown(); }
};

auto find_control_index(int slot, const char* id, const char* key,
                        PeripheralControlInfo* out_info) -> int {
  uint32_t count = 0;
  size_t sz = sizeof(count);
  if (linapple_peripheral_query_by_id(slot, id, PERIPHERAL_QUERY_CONTROLS_COUNT,
                                      &count,
                             &sz) != peripheral_ok) {
    return -1;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PeripheralControlInfo info{};
    if (controls_frontend_get_info(slot, id, i, &info) &&
        std::strcmp(info.key, key) == 0) {
      if (out_info != nullptr) {
        *out_info = info;
      }
      return static_cast<int>(i);
    }
  }
  return -1;
}

}  // namespace

TEST_CASE("Declarative controls enumerate across all active supporting cards") {
  const ControlsTestSession session;

  const auto devices = controls_frontend_list_devices();
  CHECK_FALSE(devices.empty());

  bool found_joystick = false;
  bool found_ssc = false;
  bool found_printer = false;
  bool found_clock = false;

  for (const auto& dev : devices) {
    CHECK(dev.control_count > 0U);
    if (dev.peripheral_id == "linapple.joystick") {
      CHECK(dev.slot == 0);
      found_joystick = true;
    } else if (dev.peripheral_id == "linapple.ssc") {
      found_ssc = true;
    } else if (dev.peripheral_id == "linapple.printer") {
      found_printer = true;
    } else if (dev.peripheral_id == "linapple.clock") {
      found_clock = true;
    }

    for (uint32_t i = 0; i < dev.control_count; ++i) {
      PeripheralControlInfo info{};
      REQUIRE(controls_frontend_get_info(dev.slot, dev.peripheral_id.c_str(), i,
                                         &info));
      CHECK(info.abi_version == peripheral_controls_abi_version);
      CHECK(info.index == i);
      CHECK(info.key[0] != '\0');
      CHECK(info.label[0] != '\0');

      PeripheralControlValue val{};
      REQUIRE(controls_frontend_get_value(dev.slot, dev.peripheral_id.c_str(),
                                          i, &val));
      CHECK(val.index == i);
      CHECK(val.type == info.type);
    }

    // Out-of-range index fails cleanly.
    PeripheralControlInfo oob_info{};
    CHECK_FALSE(controls_frontend_get_info(dev.slot, dev.peripheral_id.c_str(),
                                           dev.control_count, &oob_info));
    PeripheralControlValue oob_val{};
    CHECK_FALSE(controls_frontend_get_value(dev.slot, dev.peripheral_id.c_str(),
                                            dev.control_count, &oob_val));
  }

  CHECK(found_joystick);
  CHECK(found_ssc);
  CHECK(found_printer);
  CHECK(found_clock);
}

TEST_CASE("SuperSerial declarative controls validate enum, bool, and status") {
  const ControlsTestSession session;

  const int slot = linapple_peripheral_slot_of("linapple.ssc");
  REQUIRE(slot > 0);
  const char* id = "linapple.ssc";

  // Enum control: sw1_baud (default_switches_1 = 0x78 -> 9600 bps = index 14)
  PeripheralControlInfo baud_info{};
  const int baud_idx = find_control_index(slot, id, "sw1_baud", &baud_info);
  REQUIRE(baud_idx >= 0);
  CHECK(baud_info.type == control_type_enum);
  CHECK((baud_info.flags & control_flag_requires_reset) != 0U);
  CHECK(baud_info.choice_count == 16U);
  CHECK(baud_info.int_default == 14);
  CHECK(std::string(baud_info.choices[14]) == "9600");

  PeripheralControlValue val{};
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(baud_idx),
                                      &val));
  CHECK(val.int_value == 14);

  CHECK(controls_frontend_set_enum(slot, id, "sw1_baud", 6) ==
        controls_err_none);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(baud_idx),
                                      &val));
  CHECK(val.int_value == 6);

  // Out-of-range enum rejected without mutating state.
  CHECK(controls_frontend_set_enum(slot, id, "sw1_baud", -1) ==
        controls_err_out_of_range);
  CHECK(controls_frontend_set_enum(slot, id, "sw1_baud", 16) ==
        controls_err_out_of_range);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(baud_idx),
                                      &val));
  CHECK(val.int_value == 6);

  // Bool control: sw2_irq
  PeripheralControlInfo irq_info{};
  const int irq_idx = find_control_index(slot, id, "sw2_irq", &irq_info);
  REQUIRE(irq_idx >= 0);
  CHECK(irq_info.type == control_type_bool);
  CHECK((irq_info.flags & control_flag_live) != 0U);

  CHECK(controls_frontend_set_bool(slot, id, "sw2_irq", false) ==
        controls_err_none);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(irq_idx),
                                      &val));
  CHECK(val.int_value == 0);

  CHECK(controls_frontend_set_bool(slot, id, "sw2_irq", true) ==
        controls_err_none);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(irq_idx),
                                      &val));
  CHECK(val.int_value == 1);

  // Type mismatch rejected cleanly.
  CHECK(controls_frontend_set_int(slot, id, "sw2_irq", 1) ==
        controls_err_type_mismatch);
  // Unknown key rejected cleanly.
  CHECK(controls_frontend_set_bool(slot, id, "no_such_control", true) ==
        controls_err_unknown_key);
  // Read-only status rejected cleanly.
  CHECK(controls_frontend_set_string(slot, id, "active_line",
                                     control_type_status,
                                     "fake") == controls_err_read_only);
}

TEST_CASE("Joystick Slot 0 controls validate int_range bounds and action") {
  const ControlsTestSession session;

  const int slot = 0;
  const char* id = "linapple.joystick";

  PeripheralControlInfo p0_info{};
  const int p0_idx = find_control_index(slot, id, "paddle0", &p0_info);
  REQUIRE(p0_idx >= 0);
  CHECK(p0_info.type == control_type_int_range);
  CHECK(p0_info.int_min == 0);
  CHECK(p0_info.int_max == 255);
  CHECK((p0_info.flags & control_flag_live) != 0U);

  CHECK(controls_frontend_set_int(slot, id, "paddle0", 200) ==
        controls_err_none);
  PeripheralControlValue val{};
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(p0_idx),
                                      &val));
  CHECK(val.int_value == 200);

  // Out-of-range int rejected without mutating state.
  CHECK(controls_frontend_set_int(slot, id, "paddle0", -1) ==
        controls_err_out_of_range);
  CHECK(controls_frontend_set_int(slot, id, "paddle0", 256) ==
        controls_err_out_of_range);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(p0_idx),
                                      &val));
  CHECK(val.int_value == 200);

  // Action trigger centers all paddles back to 127.
  CHECK(controls_frontend_trigger_action(slot, id, "center_all") ==
        controls_err_none);
  REQUIRE(controls_frontend_get_value(slot, id, static_cast<uint32_t>(p0_idx),
                                      &val));
  CHECK(val.int_value == 127);
}

TEST_CASE("Printer and ClockCard expose read-only status and latch action") {
  const ControlsTestSession session;

  // Printer status is read-only.
  const int printer_slot = linapple_peripheral_slot_of("linapple.printer");
  REQUIRE(printer_slot > 0);
  PeripheralControlInfo st_info{};
  const int st_idx =
      find_control_index(printer_slot, "linapple.printer", "status", &st_info);
  REQUIRE(st_idx >= 0);
  CHECK(st_info.type == control_type_status);
  CHECK((st_info.flags & control_flag_read_only) != 0U);
  CHECK(controls_frontend_set_string(printer_slot, "linapple.printer", "status",
                                     control_type_status,
                                     "Busy") == controls_err_read_only);

  // ClockCard latch action updates latched_time from fixed host time source.
  const int clock_slot = linapple_peripheral_slot_of("linapple.clock");
  REQUIRE(clock_slot > 0);

  struct TimeSourceGuard {
    LinappleTimeSourceConfig saved{};
    TimeSourceGuard() { linapple_time_get_source(&saved); }
    TimeSourceGuard(const TimeSourceGuard&) = delete;
    auto operator=(const TimeSourceGuard&) -> TimeSourceGuard& = delete;
    TimeSourceGuard(TimeSourceGuard&&) = delete;
    auto operator=(TimeSourceGuard&&) -> TimeSourceGuard& = delete;
    ~TimeSourceGuard() { linapple_time_set_source(&saved); }
  };
  const TimeSourceGuard time_guard;

  LinappleTimeSourceConfig fixed{};
  fixed.mode = linapple_time_source_fixed;
  fixed.utc_offset_seconds = 0;
  // 2025-07-04 15:30:00 UTC
  constexpr int64_t fixed_july_4_2025_utc = 1751643000;
  fixed.fixed_unix_seconds = fixed_july_4_2025_utc;
  REQUIRE(linapple_time_set_source(&fixed) == linapple_ok);

  CHECK(controls_frontend_trigger_action(clock_slot, "linapple.clock",
                                         "latch_now") == controls_err_none);
  PeripheralControlInfo time_info{};
  const int time_idx = find_control_index(clock_slot, "linapple.clock",
                                          "latched_time", &time_info);
  REQUIRE(time_idx >= 0);
  PeripheralControlValue time_val{};
  REQUIRE(controls_frontend_get_value(clock_slot, "linapple.clock",
                                      static_cast<uint32_t>(time_idx),
                                      &time_val));
  CHECK(std::string(time_val.text_value) == "07/04 15:30");
}
