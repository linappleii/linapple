// SPDX-License-Identifier: GPL-2.0-only
#include "apple2/peripherals/clock/ClockCard.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/Peripheral_Controls.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "apple2/peripherals/clock/ClockCardCommands.h"

namespace {

constexpr size_t rom_size = 256;
constexpr size_t rom_slot_operand = 0x0D;
constexpr int slot_io_shift = 4;

// ProDOS 8 ThunderClock firmware emulation ($Cn00 ID, $Cn08 READ, $Cn0B WRITE).
//
// READ loads Y with the card's I/O page offset from an immediate at $0D,
// patched per instance, instead of recovering it from the stack with
// JSR $FF58 / TSX / LDA $100,X. That idiom needs the Monitor's RTS at $FF58,
// and ProDOS 1.1.1 calls the clock from its kernel with the language card
// read-enabled, where $FF58 holds $03 ("ProDOS DOES NOT HAVE $60 AT $FF58 in
// the language card", Apple Assembly Line, November 1983). The PHP/SEI/PLP
// that guarded the stack read go with it; nothing from $1B on reads X, P or
// the stack, and the NOPs keep every later offset where the BEQ at $20 and
// the RTS at $0B expect it.
const std::array<uint8_t, rom_size> clock_rom = {
    {
        0x08, 0x90, 0x28, 0xb0, 0x58, 0x00, 0x70, 0x00, 0xea, 0xea, 0xa9, 0x60,
        0xa0, 0x00, 0xea, 0xea, 0xea, 0xea, 0xea, 0xea, 0xea, 0xea, 0xea, 0xea,
        0xea, 0xea, 0xea, 0xb9, 0x8f, 0xc0, 0xa2, 0x00, 0xf0, 0x0b, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x60, 0xb9, 0x80, 0xc0,
        0xc8, 0x09, 0xb0, 0x9d, 0x00, 0x02, 0xe8, 0xb9, 0x80, 0xc0, 0xc8, 0x09,
        0xb0, 0x9d, 0x00, 0x02, 0xe8, 0xa9, 0xac, 0x9d, 0x00, 0x02, 0xe8, 0x98,
        0x29, 0x0f, 0xc9, 0x0a, 0x90, 0xdf, 0xa9, 0x80, 0x9d, 0xff, 0x01, 0x60,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb0, 0xcc,
    },
};

constexpr size_t latch_count = CLOCKCARD_LATCH_COUNT;
constexpr size_t latch_month = 0;
constexpr size_t latch_weekday = 2;
constexpr size_t latch_day = 4;
constexpr size_t latch_hour = 6;
constexpr size_t latch_minute = 8;

constexpr uint16_t io_register_mask = 0x0F;
constexpr uint8_t strobe_register = 0x0F;

constexpr int radix = 10;
constexpr uint8_t bcd_digit_max = 9;
constexpr int month_max = 12;
constexpr int weekday_max = 6;
constexpr int day_max = 31;
constexpr int hour_max = 23;
constexpr int minute_max = 59;

struct ClockCard {
  std::array<uint8_t, latch_count> latches{};
  std::array<uint8_t, rom_size> rom{};
  HostInterface* host = nullptr;
  int slot = 0;
  bool reported_missing_time = false;
};

auto set_latch_pair(ClockCard* card, size_t index, int value) -> void {
  constexpr size_t index_mask = 0x0E;
  constexpr int value_max = 100;

  const size_t base_index = index & index_mask;
  if (base_index + 1 >= latch_count) {
    return;
  }

  const int clamped_value = std::abs(value) % value_max;
  const auto digits = std::div(clamped_value, radix);

  card->latches.at(base_index) = static_cast<uint8_t>(digits.quot);
  card->latches.at(base_index + 1) = static_cast<uint8_t>(digits.rem);
}

// Latch local time fields from host platform interface.
auto update_latches(ClockCard* card) -> void {
  HostLocalTime now{};
  if (!card->host->GetLocalTime(&now)) {
    if (!card->reported_missing_time && card->host->Log != nullptr) {
      card->host->Log(card, log_warn,
                      "Clock card in slot %d: the host has no local time\n",
                      card->slot);
      card->reported_missing_time = true;
    }
    return;
  }

  set_latch_pair(card, latch_month, now.month);
  set_latch_pair(card, latch_weekday, now.weekday);
  set_latch_pair(card, latch_day, now.day_of_month);
  set_latch_pair(card, latch_hour, now.hour);
  set_latch_pair(card, latch_minute, now.minute);
}

auto pair_value(const uint8_t* latches, size_t index) -> int {
  return (latches[index] * radix) + latches[index + 1];
}

// Only the ten latch registers drive the bus. The strobe and the unmapped
// offsets leave it floating, so the read returns whatever the video scanner
// is fetching on that cycle, which only the host knows.
auto clockcard_io_read(void* instance, uint16_t program_counter,
                       uint16_t memory_address, uint8_t is_write,
                       uint8_t data_value, uint32_t executed_cycles)
    -> uint8_t {
  (void)program_counter;
  (void)is_write;
  (void)data_value;
  if (instance == nullptr) {
    return 0;
  }
  auto* card = static_cast<ClockCard*>(instance);

  const size_t register_offset = memory_address & io_register_mask;
  if (register_offset < latch_count) {
    return card->latches.at(register_offset);
  }
  if (register_offset == strobe_register) {
    update_latches(card);
  }
  return card->host->ReadFloatingBus(executed_cycles);
}

auto missing_host_member(const HostInterface* host) -> const char* {
  if (host->RegisterIO == nullptr) {
    return "RegisterIO";
  }
  if (host->RegisterCxROM == nullptr) {
    return "RegisterCxROM";
  }
  if (host->GetLocalTime == nullptr) {
    return "GetLocalTime";
  }
  if (host->ReadFloatingBus == nullptr) {
    return "ReadFloatingBus";
  }
  return nullptr;
}

auto clockcard_abi_init(int slot, HostInterface* host) -> void* {
  if (host == nullptr) {
    return nullptr;
  }
  const char* missing = missing_host_member(host);
  if (missing != nullptr) {
    if (host->Log != nullptr) {
      host->Log(nullptr, log_error,
                "Clock card in slot %d: the host offers no %s\n", slot,
                missing);
    }
    return nullptr;
  }

  auto card = std::unique_ptr<ClockCard>(new (std::nothrow) ClockCard());
  if (!card) {
    return nullptr;
  }
  card->slot = slot;
  card->host = host;
  card->rom = clock_rom;
  card->rom.at(rom_slot_operand) = static_cast<uint8_t>(slot << slot_io_shift);

  host->RegisterCxROM(slot, card->rom.data());
  host->RegisterIO(slot, clockcard_io_read, nullptr, nullptr, nullptr);

  return card.release();
}

// Retain latched time across RESET.
auto clockcard_abi_reset(void* instance) -> void { (void)instance; }

auto clockcard_abi_shutdown(void* instance) -> void {
  if (instance == nullptr) {
    return;
  }

  std::unique_ptr<ClockCard> card(static_cast<ClockCard*>(instance));
}

constexpr uint32_t clockcard_control_count = 2;

auto clockcard_fill_control_info(uint32_t index, PeripheralControlInfo* out)
    -> bool {
  std::memset(out, 0, sizeof(*out));
  out->index = index;
  out->abi_version = peripheral_controls_abi_version;

  if (index == 0) {
    out->type = control_type_status;
    out->flags = control_flag_read_only;
    std::snprintf(out->key, sizeof(out->key), "%s", "latched_time");
    std::snprintf(out->label, sizeof(out->label), "%s", "Latched Time");
    std::snprintf(out->description, sizeof(out->description), "%s",
                  "Last BCD timestamp latched by ThunderClock (MM/DD HH:MM)");
    return true;
  }
  if (index == 1) {
    out->type = control_type_action;
    out->flags = control_flag_live;
    std::snprintf(out->key, sizeof(out->key), "%s", "latch_now");
    std::snprintf(out->label, sizeof(out->label), "%s", "Latch Current Time");
    std::snprintf(out->description, sizeof(out->description), "%s",
                  "Strobe clock card to refresh latches from host time source");
    return true;
  }
  return false;
}

auto clockcard_handle_control_set(ClockCard* card, const void* data,
                                  size_t size) -> ControlsError {
  if (data == nullptr || size != sizeof(PeripheralControlSetCmd)) {
    return controls_err_invalid_argument;
  }
  PeripheralControlSetCmd cmd{};
  std::memcpy(&cmd, data, sizeof(cmd));
  cmd.key[sizeof(cmd.key) - 1] = '\0';
  if (std::strcmp(cmd.key, "latched_time") == 0) {
    return controls_err_read_only;
  }
  if (std::strcmp(cmd.key, "latch_now") != 0) {
    return controls_err_unknown_key;
  }
  if (cmd.type != control_type_action) {
    return controls_err_type_mismatch;
  }
  update_latches(card);
  return controls_err_none;
}

auto clockcard_abi_command(void* instance, uint32_t cmd_id, const void* data,
                           size_t size) -> PeripheralStatus {
  if (instance == nullptr) {
    return peripheral_error;
  }
  if (cmd_id == PERIPHERAL_CMD_CONTROL_SET) {
    return static_cast<PeripheralStatus>(clockcard_handle_control_set(
        static_cast<ClockCard*>(instance), data, size));
  }
  return peripheral_incompatible;
}

auto clockcard_abi_query(void* instance, uint32_t query_id, void* out,
                         size_t* size) -> PeripheralStatus {
  if (instance == nullptr || size == nullptr) {
    return peripheral_error;
  }
  const auto* card = static_cast<const ClockCard*>(instance);

  if (query_id == PERIPHERAL_QUERY_CONTROLS_COUNT) {
    if (out == nullptr) {
      *size = sizeof(uint32_t);
      return peripheral_ok;
    }
    if (*size < sizeof(uint32_t)) {
      *size = sizeof(uint32_t);
      return peripheral_error;
    }
    std::memcpy(out, &clockcard_control_count, sizeof(uint32_t));
    *size = sizeof(uint32_t);
    return peripheral_ok;
  }
  if (query_id == PERIPHERAL_QUERY_CONTROL_INFO) {
    if (out == nullptr) {
      *size = sizeof(PeripheralControlInfo);
      return peripheral_ok;
    }
    if (*size < sizeof(PeripheralControlInfo)) {
      *size = sizeof(PeripheralControlInfo);
      return peripheral_error;
    }
    PeripheralControlInfo req{};
    std::memcpy(&req, out, sizeof(req));
    PeripheralControlInfo info{};
    if (!clockcard_fill_control_info(req.index, &info)) {
      return peripheral_error;
    }
    std::memcpy(out, &info, sizeof(info));
    *size = sizeof(info);
    return peripheral_ok;
  }
  if (query_id == PERIPHERAL_QUERY_CONTROL_VALUE) {
    if (out == nullptr) {
      *size = sizeof(PeripheralControlValue);
      return peripheral_ok;
    }
    if (*size < sizeof(PeripheralControlValue)) {
      *size = sizeof(PeripheralControlValue);
      return peripheral_error;
    }
    PeripheralControlValue req{};
    std::memcpy(&req, out, sizeof(req));
    if (req.index >= clockcard_control_count) {
      return peripheral_error;
    }
    PeripheralControlValue val{};
    val.index = req.index;
    if (req.index == 0) {
      val.type = control_type_status;
      std::snprintf(val.text_value, sizeof(val.text_value),
                    "%02d/%02d %02d:%02d",
                    pair_value(card->latches.data(), latch_month),
                    pair_value(card->latches.data(), latch_day),
                    pair_value(card->latches.data(), latch_hour),
                    pair_value(card->latches.data(), latch_minute));
    } else {
      val.type = control_type_action;
    }
    std::memcpy(out, &val, sizeof(val));
    *size = sizeof(val);
    return peripheral_ok;
  }
  return peripheral_incompatible;
}

static_assert(sizeof(ClockCardSaveState) == 32,
              "the clock card's state frame is part of the plugin ABI");
static_assert(offsetof(ClockCardSaveState, version) == 0,
              "the frame header is version then size");
static_assert(offsetof(ClockCardSaveState, struct_size) == 4,
              "the frame header is version then size");
static_assert(offsetof(ClockCardSaveState, fixed_epoch) == 8,
              "the pin fields keep their place so every frame written loads");
static_assert(offsetof(ClockCardSaveState, latches) == 16,
              "the latches sit where every frame written has them");
static_assert(offsetof(ClockCardSaveState, use_fixed_epoch) == 26,
              "the latches fill bytes 16 through 25");
static_assert(offsetof(ClockCardSaveState, reserved) == 27,
              "the pin flag is the byte after the latches");

auto clockcard_abi_save_state(void* instance, void* state_buffer,
                              size_t* buffer_size) -> PeripheralStatus {
  if (buffer_size == nullptr) {
    return peripheral_error;
  }

  constexpr size_t required_size = sizeof(ClockCardSaveState);
  if (state_buffer == nullptr) {
    *buffer_size = required_size;
    return peripheral_ok;
  }

  if (instance == nullptr || *buffer_size < required_size) {
    return peripheral_error;
  }

  const auto* card = static_cast<const ClockCard*>(instance);
  ClockCardSaveState state{};
  state.version = CLOCKCARD_STATE_VERSION;
  state.struct_size = static_cast<uint32_t>(required_size);
  std::copy(card->latches.begin(), card->latches.end(), state.latches);
  std::memcpy(state_buffer, &state, required_size);

  *buffer_size = required_size;
  return peripheral_ok;
}

auto latches_form_a_calendar(const uint8_t* latches) -> bool {
  for (size_t i = 0; i < latch_count; ++i) {
    if (latches[i] > bcd_digit_max) {
      return false;
    }
  }
  return latches[latch_weekday] == 0 &&
         pair_value(latches, latch_month) <= month_max &&
         latches[latch_weekday + 1] <= weekday_max &&
         pair_value(latches, latch_day) <= day_max &&
         pair_value(latches, latch_hour) <= hour_max &&
         pair_value(latches, latch_minute) <= minute_max;
}

// Load state bounded by recorded struct_size.
auto clockcard_abi_load_state(void* instance, const void* state_buffer,
                              size_t buffer_size) -> PeripheralStatus {
  constexpr size_t header_size = offsetof(ClockCardSaveState, fixed_epoch);
  if (instance == nullptr || state_buffer == nullptr ||
      buffer_size < header_size) {
    return peripheral_error;
  }

  ClockCardSaveState state{};
  std::memcpy(&state, state_buffer, header_size);
  if (state.struct_size != sizeof(state) || buffer_size < state.struct_size) {
    return peripheral_error;
  }
  if (state.version != CLOCKCARD_STATE_VERSION) {
    return peripheral_error;
  }

  std::memcpy(&state, state_buffer, state.struct_size);
  if (!latches_form_a_calendar(state.latches)) {
    return peripheral_error;
  }

  auto* card = static_cast<ClockCard*>(instance);
  std::copy_n(state.latches, latch_count, card->latches.begin());
  return peripheral_ok;
}

}  // namespace

static Peripheral clockcard_peripheral = {
    .abi_version = LINAPPLE_ABI_VERSION,
    .id = "linapple.clock",
    .name = "Clock Card",
    .description = "ThunderClock-compatible ProDOS clock",
    .author = "LinApple Contributors",
    .version = VERSIONSTRING,
    .compatible_slots = PERIPHERAL_MASK_EXPANSION,
    .default_slot = -1,
    .init = clockcard_abi_init,
    .reset = clockcard_abi_reset,
    .shutdown = clockcard_abi_shutdown,
    .think = nullptr,
    .on_vblank = nullptr,
    .save_state = clockcard_abi_save_state,
    .load_state = clockcard_abi_load_state,
    .command = clockcard_abi_command,
    .query = clockcard_abi_query,
};

// Peripheral registry requires non-const pointer.
auto clockcard_get_descriptor() -> Peripheral* { return &clockcard_peripheral; }

PERIPHERAL_REGISTER(clockcard_peripheral)
