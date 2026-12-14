// SPDX-License-Identifier: GPL-2.0-only
#include "apple2/peripherals/super_serial_card/SuperSerial.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "apple2/chips/6551.h"
#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/Peripheral_Controls.h"
#include "apple2/peripherals/Peripheral_Subsystems.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "apple2/peripherals/super_serial_card/SuperSerialCommands.h"
#include "apple2/peripherals/super_serial_card/SuperSerialRom.h"

namespace {

constexpr int min_slot = 1;
constexpr int max_slot = 7;
constexpr uint16_t io_register_mask = 0x0F;
// A3 = 1, A2 = 0 selects the 6551, A1-A0 the register (1981 manual p. 47).
constexpr uint16_t acia_select_mask = 0x0C;
constexpr uint16_t acia_selected = 0x08;
constexpr double millihertz_per_hertz = 1000.0;

// SW1 OFF OFF OFF ON ON ON ON, SW2 ON ON ON ON OFF ON OFF: communications
// mode, 9600 8N1, no LF after CR, interrupts to the slot. Neither manual
// states a factory setting; this is the 1981 manual's communications example
// (Table 3-1) at the card's top rate.
constexpr uint8_t default_switches_1 = 0x78;
constexpr uint8_t default_switches_2 = 0x2F;
constexpr uint8_t switch_bit_7 = 0x80;
// SW2-6 ON connects the ACIA's IRQ to the slot (1981 manual p. 47).
constexpr uint8_t switch_2_6 = 0x20;
constexpr uint16_t switches_1_offset = 1;
constexpr uint16_t switches_2_offset = 2;
// Two 74LS365 buffers (1981 manual p. 47; Table A-7 p. 54): $C0n1 holds
// SW1-1..4 in bits 7-4 and SW1-5..6 in bits 1-0; $C0n2 holds SW2-1 in bit 7,
// SW2-2 in bit 5, SW2-3..5 in bits 3-1 and CTS in bit 0. A closed switch and
// an asserted CTS read 0. The undriven bits read 1 through the data-bus
// pull-ups (p. 48; inferred, the firmware masks them off).
constexpr uint8_t switches_1_undriven = 0x0C;
constexpr uint8_t switches_2_undriven = 0x50;
constexpr uint8_t cts_deasserted = 0x01;

static_assert(sizeof(SuperSerialSaveState) == 56,
              "the serial card's state frame is part of the plugin ABI");
static_assert(offsetof(SuperSerialSaveState, version) == 0,
              "the frame header is version then size");
static_assert(offsetof(SuperSerialSaveState, struct_size) == 4,
              "the frame header is version then size");
static_assert(offsetof(SuperSerialSaveState, rx_count) == 8,
              "the dead fields keep their place so every frame written loads");
static_assert(offsetof(SuperSerialSaveState, control_byte) == 12,
              "the control register sits where every frame written has it");
static_assert(offsetof(SuperSerialSaveState, command_byte) == 13,
              "the command register sits where every frame written has it");
static_assert(offsetof(SuperSerialSaveState, is_irq_pending) == 14,
              "the IRQ latch sits where every frame written has it");
static_assert(offsetof(SuperSerialSaveState, is_rx_irq_enabled) == 15,
              "the dead fields keep their place so every frame written loads");
static_assert(offsetof(SuperSerialSaveState, is_tx_irq_enabled) == 16,
              "the dead fields keep their place so every frame written loads");
static_assert(offsetof(SuperSerialSaveState, was_tx_written) == 17,
              "the dead fields keep their place so every frame written loads");
static_assert(offsetof(SuperSerialSaveState, rx_buffer) == 18,
              "the dead fields keep their place so every frame written loads");
static_assert(offsetof(SuperSerialSaveState, status_latches) == 27,
              "the latch byte is the one byte older frames held in reserve");
static_assert(offsetof(SuperSerialSaveState, config) == 28,
              "the dead fields keep their place so every frame written loads");
static_assert(sizeof(SuperSerialSaveState::config) == 24,
              "the dead fields keep their size so every frame written loads");
static_assert(
    offsetof(SuperSerialSaveState, receive_data) == 52,
    "the data bytes take the four bytes older frames held in reserve");
static_assert(
    offsetof(SuperSerialSaveState, transmit_data) == 53,
    "the data bytes take the four bytes older frames held in reserve");
static_assert(
    offsetof(SuperSerialSaveState, shift_data) == 54,
    "the data bytes take the four bytes older frames held in reserve");
static_assert(offsetof(SuperSerialSaveState, reserved1) == 55,
              "one reserved byte remains");

struct SuperSerialCard {
  HostInterface* host = nullptr;
  void* sink = nullptr;
  int slot = 0;
  SuperSerialSwitches switches{default_switches_1, default_switches_2};
  Acia6551 acia;
  AciaLine line_sent;
  bool slot_irq = false;
};

auto switch_reads_0(uint8_t image, int number) -> bool {
  return (image & static_cast<uint8_t>(1U << (number - 1))) != 0;
}

auto switches_1_byte(const SuperSerialCard* card) -> uint8_t {
  const uint8_t image = card->switches.sw1;
  uint8_t byte = switches_1_undriven;
  byte |= switch_reads_0(image, 1) ? 0 : 0x80;
  byte |= switch_reads_0(image, 2) ? 0 : 0x40;
  byte |= switch_reads_0(image, 3) ? 0 : 0x20;
  byte |= switch_reads_0(image, 4) ? 0 : 0x10;
  byte |= switch_reads_0(image, 5) ? 0 : 0x02;
  byte |= switch_reads_0(image, 6) ? 0 : 0x01;
  return byte;
}

auto switches_2_byte(const SuperSerialCard* card) -> uint8_t {
  const uint8_t image = card->switches.sw2;
  uint8_t byte = switches_2_undriven;
  byte |= switch_reads_0(image, 1) ? 0 : 0x80;
  byte |= switch_reads_0(image, 2) ? 0 : 0x20;
  byte |= switch_reads_0(image, 3) ? 0 : 0x08;
  byte |= switch_reads_0(image, 4) ? 0 : 0x04;
  byte |= switch_reads_0(image, 5) ? 0 : 0x02;
  byte |= (card->acia.lines & acia_line::cts) != 0 ? 0 : cts_deasserted;
  return byte;
}

// A host with nothing to say reads as no cable: the card's 15 kOhm pull-ups
// assert all three inputs (1981 manual p. 48).
auto host_lines(SuperSerialCard* card) -> uint8_t {
  uint8_t mask = 0;
  if (card->host->SinkGetLines(card->sink, &mask)) {
    return mask & acia_line::all_asserted;
  }
  return acia_line::all_asserted;
}

auto send_bytes(SuperSerialCard* card, uint64_t now) -> void {
  uint8_t byte = 0;
  while (acia_step(&card->acia, now, &byte)) {
    card->host->SinkWrite(card->sink, byte);
  }
}

// The far end is taken to honour RTS: a byte leaves the host only once the
// receiver can hold it, so a slow reader sees bytes wait rather than an
// overrun, and a disabled receiver's bytes wait instead of being lost as on
// hardware.
auto pull_byte(SuperSerialCard* card, uint64_t now) -> void {
  if (!acia_rx_ready(&card->acia)) {
    return;
  }
  uint8_t byte = 0;
  if (card->host->SinkRead(card->sink, &byte)) {
    acia_rx_start(&card->acia, byte, 0, now);
  }
}

auto send_line(SuperSerialCard* card) -> void {
  acia_line_view(&card->acia, &card->line_sent);
  PeripheralSerialLine line{};
  line.baud = card->line_sent.baud;
  line.data_bits = card->line_sent.data_bits;
  line.parity = card->line_sent.parity;
  line.stop_half_bits = card->line_sent.stop_half_bits;
  line.dtr = card->line_sent.dtr;
  line.rts = card->line_sent.rts;
  line.brk = card->line_sent.brk;
  card->host->SinkSetLine(card->sink, &line);
}

auto follow_line(SuperSerialCard* card) -> void {
  AciaLine line;
  acia_line_view(&card->acia, &line);
  const AciaLine& sent = card->line_sent;
  if (line.baud == sent.baud && line.data_bits == sent.data_bits &&
      line.parity == sent.parity &&
      line.stop_half_bits == sent.stop_half_bits && line.dtr == sent.dtr &&
      line.rts == sent.rts && line.brk == sent.brk) {
    return;
  }
  send_line(card);
}

auto follow_irq(SuperSerialCard* card) -> void {
  const bool level =
      acia_irq(&card->acia) && (card->switches.sw2 & switch_2_6) != 0;
  if (level == card->slot_irq) {
    return;
  }
  card->slot_irq = level;
  card->host->AssertIrq(card->slot, level);
}

auto sync(SuperSerialCard* card) -> uint64_t {
  const uint64_t now = card->host->GetCycles();
  acia_set_lines(&card->acia, host_lines(card), now);
  send_bytes(card, now);
  return now;
}

// The wake lands TDRE, RDRF and the receiver's free point within one
// instruction of their cycle; an idle chip's 0 cancels it.
auto settle(SuperSerialCard* card, uint64_t now) -> void {
  send_bytes(card, now);
  pull_byte(card, now);
  follow_line(card);
  follow_irq(card);
  card->host->ScheduleEvent(card, acia_next_event(&card->acia));
}

auto super_serial_io_read(void* instance, uint16_t program_counter,
                          uint16_t memory_address, uint8_t is_write,
                          uint8_t data_value, uint32_t executed_cycles)
    -> uint8_t {
  (void)program_counter;
  (void)data_value;
  (void)is_write;
  if (instance == nullptr) {
    return 0;
  }
  auto* card = static_cast<SuperSerialCard*>(instance);
  const uint64_t now = sync(card);
  const uint16_t offset = memory_address & io_register_mask;
  uint8_t value = 0;
  if ((offset & acia_select_mask) == acia_selected) {
    value = acia_read(&card->acia, static_cast<uint8_t>(offset), now);
  } else if (offset == switches_1_offset) {
    value = switches_1_byte(card);
  } else if (offset == switches_2_offset) {
    value = switches_2_byte(card);
  } else {
    // Floating bus or $FF from the pull-ups depends on when the card's LS245
    // is enabled, which the legible part of the schematic does not settle
    // (1981 manual p. 48).
    value = card->host->ReadFloatingBus(executed_cycles);
  }
  settle(card, now);
  return value;
}

auto super_serial_io_write(void* instance, uint16_t program_counter,
                           uint16_t memory_address, uint8_t is_write,
                           uint8_t data_value, uint32_t executed_cycles)
    -> uint8_t {
  (void)program_counter;
  (void)executed_cycles;
  (void)is_write;
  if (instance == nullptr) {
    return 0;
  }
  auto* card = static_cast<SuperSerialCard*>(instance);
  const uint64_t now = sync(card);
  const uint16_t offset = memory_address & io_register_mask;
  if ((offset & acia_select_mask) == acia_selected) {
    uint8_t byte = 0;
    if (acia_write(&card->acia, static_cast<uint8_t>(offset), data_value, now,
                   &byte)) {
      card->host->SinkWrite(card->sink, byte);
    }
  }
  settle(card, now);
  return 0;
}

// Better no card than a phantom one; the log names the member. Log itself is
// the one refusal nothing can report.
auto missing_host_member(const HostInterface* host) -> const char* {
  if (host->AssertIrq == nullptr) {
    return "AssertIrq";
  }
  if (host->RegisterIO == nullptr) {
    return "RegisterIO";
  }
  if (host->RegisterCxROM == nullptr) {
    return "RegisterCxROM";
  }
  if (host->RegisterExpansionROM == nullptr) {
    return "RegisterExpansionROM";
  }
  if (host->GetCycles == nullptr) {
    return "GetCycles";
  }
  if (host->GetClockHz == nullptr) {
    return "GetClockHz";
  }
  if (host->ReadFloatingBus == nullptr) {
    return "ReadFloatingBus";
  }
  if (host->SinkOpen == nullptr) {
    return "SinkOpen";
  }
  if (host->SinkWrite == nullptr) {
    return "SinkWrite";
  }
  if (host->SinkClose == nullptr) {
    return "SinkClose";
  }
  if (host->SinkRead == nullptr) {
    return "SinkRead";
  }
  if (host->SinkSetLine == nullptr) {
    return "SinkSetLine";
  }
  if (host->SinkGetLines == nullptr) {
    return "SinkGetLines";
  }
  if (host->ScheduleEvent == nullptr) {
    return "ScheduleEvent";
  }
  return nullptr;
}

auto super_serial_abi_init(int slot, HostInterface* host) -> void* {
  if (host == nullptr || host->Log == nullptr) {
    return nullptr;
  }
  const char* missing = missing_host_member(host);
  if (missing != nullptr) {
    host->Log(nullptr, log_error,
              "Super Serial Card in slot %d: the host offers no %s\n", slot,
              missing);
    return nullptr;
  }
  if (slot < min_slot || slot > max_slot) {
    host->Log(nullptr, log_error,
              "Super Serial Card in slot %d: an expansion card sits in slots "
              "1 to 7\n",
              slot);
    return nullptr;
  }

  auto card =
      std::unique_ptr<SuperSerialCard>(new (std::nothrow) SuperSerialCard());
  if (!card) {
    return nullptr;
  }
  card->host = host;
  card->slot = slot;
  card->sink = host->SinkOpen(card.get(), slot, peripheral_sink_serial);
  if (card->sink == nullptr) {
    host->Log(nullptr, log_error,
              "Super Serial Card in slot %d: the host has no serial line for "
              "the slot\n",
              slot);
    return nullptr;
  }

  // The ACIA runs from the card's own 1.8432 MHz crystal (1981 manual p. 45),
  // so a character time in 6502 cycles varies with the machine's clock.
  acia_set_clock_mhz(&card->acia,
                     static_cast<uint64_t>(std::llround(host->GetClockHz() *
                                                        millihertz_per_hertz)));
  const uint64_t now = host->GetCycles();
  acia_reset(&card->acia, now);
  acia_set_lines(&card->acia, host_lines(card.get()), now);

  host->RegisterCxROM(slot,
                      super_serial_rom.data() + super_serial_rom_slot_page);
  host->RegisterExpansionROM(slot, super_serial_rom.data());
  host->RegisterIO(slot, super_serial_io_read, super_serial_io_write, nullptr,
                   nullptr);
  send_line(card.get());

  return card.release();
}

// RESET reaches the ACIA (inferred; the schematic's trace is not legible,
// 1981 manual p. 100), so Ctrl-Reset drops DTR and RTS. The switches survive.
auto super_serial_abi_reset(void* instance) -> void {
  if (instance == nullptr) {
    return;
  }
  auto* card = static_cast<SuperSerialCard*>(instance);
  const uint64_t now = card->host->GetCycles();
  acia_reset(&card->acia, now);
  acia_set_lines(&card->acia, host_lines(card), now);
  send_line(card);
  follow_irq(card);
  card->host->ScheduleEvent(card, 0);
}

auto super_serial_abi_shutdown(void* instance) -> void {
  if (instance == nullptr) {
    return;
  }
  std::unique_ptr<SuperSerialCard> card(
      static_cast<SuperSerialCard*>(instance));
  if (card->slot_irq) {
    card->host->AssertIrq(card->slot, false);
  }
  card->host->SinkClose(card->sink);
}

auto super_serial_abi_think(void* instance, uint32_t elapsed_cycles) -> void {
  (void)elapsed_cycles;
  if (instance == nullptr) {
    return;
  }
  auto* card = static_cast<SuperSerialCard*>(instance);
  const uint64_t now = sync(card);
  settle(card, now);
}

constexpr uint32_t ssc_control_count = 5;
constexpr uint8_t ssc_sw1_baud_mask = 0x0F;
constexpr uint8_t ssc_sw1_mode_shift = 4;
constexpr uint8_t ssc_sw1_mode_mask = 0x03;
constexpr uint8_t ssc_sw2_auto_lf_bit = 0x10;

// SW1-1..4 sit in sw1 bits 0..3 (1 = ON/closed), while the card's 74LS365
// presents them at $C0n1 bits 7..4 bit-reversed and inverted (closed = 0).
// Converting between the two is an involution: bit-reverse the low nibble and
// invert it so 0b1000 (default_switches_1 & 0x0F) <-> 0b1110 (14 = 9600 bps).
auto ssc_sw1_nibble_to_baud_index(uint8_t sw1_nibble) -> int32_t {
  const uint8_t b0 = (sw1_nibble & 0x01U) != 0U ? 0U : 0x08U;
  const uint8_t b1 = (sw1_nibble & 0x02U) != 0U ? 0U : 0x04U;
  const uint8_t b2 = (sw1_nibble & 0x04U) != 0U ? 0U : 0x02U;
  const uint8_t b3 = (sw1_nibble & 0x08U) != 0U ? 0U : 0x01U;
  return static_cast<int32_t>(b0 | b1 | b2 | b3);
}

auto ssc_baud_index_to_sw1_nibble(int32_t baud_index) -> uint8_t {
  return static_cast<uint8_t>(
      ssc_sw1_nibble_to_baud_index(static_cast<uint8_t>(baud_index & 0x0F)));
}

auto ssc_copy_cstr(char* dst, size_t dst_size, const char* src) -> void {
  if (dst == nullptr || dst_size == 0) {
    return;
  }
  if (src == nullptr) {
    dst[0] = '\0';
    return;
  }
  std::snprintf(dst, dst_size, "%s", src);
}

auto ssc_fill_control_info(uint32_t index, PeripheralControlInfo* out) -> bool {
  static constexpr const char* baud_labels[16] = {
      "External", "50",   "75",   "110",  "135",  "150",  "300",  "600",
      "1200",     "1800", "2400", "3600", "4800", "7200", "9600", "19200",
  };
  static constexpr const char* mode_labels[4] = {
      "SIC P8",
      "Printer",
      "SIC P8A",
      "Communications",
  };
  std::memset(out, 0, sizeof(*out));
  out->index = index;
  out->abi_version = peripheral_controls_abi_version;

  switch (index) {
    case 0:
      out->type = control_type_enum;
      out->flags = control_flag_live | control_flag_requires_reset;
      out->int_min = 0;
      out->int_max = 15;
      out->int_default =
          ssc_sw1_nibble_to_baud_index(default_switches_1 & ssc_sw1_baud_mask);
      out->choice_count = 16;
      ssc_copy_cstr(out->key, sizeof(out->key), "sw1_baud");
      ssc_copy_cstr(out->label, sizeof(out->label), "SW1 Baud Rate");
      ssc_copy_cstr(out->description, sizeof(out->description),
                    "DIP switch bank 1 bits 1-4 (default baud rate)");
      for (uint32_t i = 0; i < 16; ++i) {
        ssc_copy_cstr(out->choices[i], sizeof(out->choices[i]), baud_labels[i]);
      }
      return true;
    case 1:
      out->type = control_type_enum;
      out->flags = control_flag_live | control_flag_requires_reset;
      out->int_min = 0;
      out->int_max = 3;
      out->int_default =
          (default_switches_1 >> ssc_sw1_mode_shift) & ssc_sw1_mode_mask;
      out->choice_count = 4;
      ssc_copy_cstr(out->key, sizeof(out->key), "sw1_mode");
      ssc_copy_cstr(out->label, sizeof(out->label), "SW1 Mode");
      ssc_copy_cstr(out->description, sizeof(out->description),
                    "DIP switch bank 1 bits 5-6 (firmware operating mode)");
      for (uint32_t i = 0; i < 4; ++i) {
        ssc_copy_cstr(out->choices[i], sizeof(out->choices[i]), mode_labels[i]);
      }
      return true;
    case 2:
      out->type = control_type_bool;
      out->flags = control_flag_live;
      out->int_min = 0;
      out->int_max = 1;
      out->int_default =
          (default_switches_2 & ssc_sw2_auto_lf_bit) != 0 ? 1 : 0;
      ssc_copy_cstr(out->key, sizeof(out->key), "sw2_auto_lf");
      ssc_copy_cstr(out->label, sizeof(out->label), "SW2 Auto LF After CR");
      ssc_copy_cstr(out->description, sizeof(out->description),
                    "DIP switch 2-5 (insert line feed after carriage return)");
      return true;
    case 3:
      out->type = control_type_bool;
      out->flags = control_flag_live;
      out->int_min = 0;
      out->int_max = 1;
      out->int_default = (default_switches_2 & switch_2_6) != 0 ? 1 : 0;
      ssc_copy_cstr(out->key, sizeof(out->key), "sw2_irq");
      ssc_copy_cstr(out->label, sizeof(out->label), "SW2 Interrupts Enabled");
      ssc_copy_cstr(out->description, sizeof(out->description),
                    "DIP switch 2-6 (connect 6551 ACIA IRQ to slot)");
      return true;
    case 4:
      out->type = control_type_status;
      out->flags = control_flag_read_only;
      ssc_copy_cstr(out->key, sizeof(out->key), "active_line");
      ssc_copy_cstr(out->label, sizeof(out->label), "Active ACIA Line");
      ssc_copy_cstr(out->description, sizeof(out->description),
                    "Current 6551 ACIA baud and framing");
      return true;
    default:
      return false;
  }
}

auto ssc_fill_control_value(const SuperSerialCard* card, uint32_t index,
                            PeripheralControlValue* out) -> bool {
  std::memset(out, 0, sizeof(*out));
  out->index = index;
  switch (index) {
    case 0:
      out->type = control_type_enum;
      out->int_value =
          ssc_sw1_nibble_to_baud_index(card->switches.sw1 & ssc_sw1_baud_mask);
      return true;
    case 1:
      out->type = control_type_enum;
      out->int_value =
          (card->switches.sw1 >> ssc_sw1_mode_shift) & ssc_sw1_mode_mask;
      return true;
    case 2:
      out->type = control_type_bool;
      out->int_value = (card->switches.sw2 & ssc_sw2_auto_lf_bit) != 0 ? 1 : 0;
      return true;
    case 3:
      out->type = control_type_bool;
      out->int_value = (card->switches.sw2 & switch_2_6) != 0 ? 1 : 0;
      return true;
    case 4:
      out->type = control_type_status;
      if (card->line_sent.baud > 0) {
        std::snprintf(out->text_value, sizeof(out->text_value), "%u bps",
                      card->line_sent.baud);
      } else {
        ssc_copy_cstr(out->text_value, sizeof(out->text_value), "Idle");
      }
      return true;
    default:
      return false;
  }
}

auto super_serial_handle_control_set(SuperSerialCard* card, const void* payload,
                                     size_t payload_size) -> ControlsError {
  if (payload == nullptr || payload_size != sizeof(PeripheralControlSetCmd)) {
    return controls_err_invalid_argument;
  }
  PeripheralControlSetCmd cmd{};
  std::memcpy(&cmd, payload, sizeof(cmd));
  cmd.key[sizeof(cmd.key) - 1] = '\0';

  if (std::strcmp(cmd.key, "sw1_baud") == 0) {
    if (cmd.type != control_type_enum) {
      return controls_err_type_mismatch;
    }
    if (cmd.int_value < 0 || cmd.int_value > 15) {
      return controls_err_out_of_range;
    }
    card->switches.sw1 = static_cast<uint8_t>(
        (card->switches.sw1 & ~ssc_sw1_baud_mask) |
        (ssc_baud_index_to_sw1_nibble(cmd.int_value) & ssc_sw1_baud_mask));
    return controls_err_none;
  }
  if (std::strcmp(cmd.key, "sw1_mode") == 0) {
    if (cmd.type != control_type_enum) {
      return controls_err_type_mismatch;
    }
    if (cmd.int_value < 0 || cmd.int_value > 3) {
      return controls_err_out_of_range;
    }
    const auto cleared = static_cast<uint8_t>(
        card->switches.sw1 &
        static_cast<uint8_t>(~(ssc_sw1_mode_mask << ssc_sw1_mode_shift)));
    card->switches.sw1 = static_cast<uint8_t>(
        cleared | ((static_cast<uint8_t>(cmd.int_value) & ssc_sw1_mode_mask)
                   << ssc_sw1_mode_shift));
    return controls_err_none;
  }
  if (std::strcmp(cmd.key, "sw2_auto_lf") == 0) {
    if (cmd.type != control_type_bool) {
      return controls_err_type_mismatch;
    }
    if (cmd.int_value != 0 && cmd.int_value != 1) {
      return controls_err_out_of_range;
    }
    if (cmd.int_value != 0) {
      card->switches.sw2 |= ssc_sw2_auto_lf_bit;
    } else {
      card->switches.sw2 &= static_cast<uint8_t>(~ssc_sw2_auto_lf_bit);
    }
    return controls_err_none;
  }
  if (std::strcmp(cmd.key, "sw2_irq") == 0) {
    if (cmd.type != control_type_bool) {
      return controls_err_type_mismatch;
    }
    if (cmd.int_value != 0 && cmd.int_value != 1) {
      return controls_err_out_of_range;
    }
    if (cmd.int_value != 0) {
      card->switches.sw2 |= switch_2_6;
    } else {
      card->switches.sw2 &= static_cast<uint8_t>(~switch_2_6);
    }
    follow_irq(card);
    return controls_err_none;
  }
  if (std::strcmp(cmd.key, "active_line") == 0) {
    return controls_err_read_only;
  }
  return controls_err_unknown_key;
}

auto super_serial_abi_command(void* instance, uint32_t command_id,
                              const void* payload, size_t payload_size)
    -> PeripheralStatus {
  if (instance == nullptr) {
    return peripheral_error;
  }
  if (command_id == PERIPHERAL_CMD_CONTROL_SET) {
    return static_cast<PeripheralStatus>(super_serial_handle_control_set(
        static_cast<SuperSerialCard*>(instance), payload, payload_size));
  }
  if (!peripheral_cmd_is_mine(command_id, PERIPHERAL_SUBSYSTEM_SERIAL)) {
    return peripheral_incompatible;
  }
  if (command_id != SUPER_SERIAL_CMD_SET_SWITCHES) {
    return peripheral_incompatible;
  }
  if (payload == nullptr || payload_size != sizeof(SuperSerialSwitches)) {
    return peripheral_error;
  }
  SuperSerialSwitches switches{};
  std::memcpy(&switches, payload, sizeof(switches));
  if ((switches.sw1 & switch_bit_7) != 0 ||
      (switches.sw2 & switch_bit_7) != 0) {
    return peripheral_error;
  }
  auto* card = static_cast<SuperSerialCard*>(instance);
  card->switches = switches;
  follow_irq(card);
  return peripheral_ok;
}

auto super_serial_abi_query(void* instance, uint32_t query_id, void* output,
                            size_t* output_size) -> PeripheralStatus {
  if (instance == nullptr || output_size == nullptr) {
    return peripheral_error;
  }
  const auto* card = static_cast<const SuperSerialCard*>(instance);

  if (query_id == PERIPHERAL_QUERY_CONTROLS_COUNT) {
    if (output == nullptr) {
      *output_size = sizeof(uint32_t);
      return peripheral_ok;
    }
    if (*output_size < sizeof(uint32_t)) {
      *output_size = sizeof(uint32_t);
      return peripheral_error;
    }
    std::memcpy(output, &ssc_control_count, sizeof(uint32_t));
    *output_size = sizeof(uint32_t);
    return peripheral_ok;
  }
  if (query_id == PERIPHERAL_QUERY_CONTROL_INFO) {
    if (output == nullptr) {
      *output_size = sizeof(PeripheralControlInfo);
      return peripheral_ok;
    }
    if (*output_size < sizeof(PeripheralControlInfo)) {
      *output_size = sizeof(PeripheralControlInfo);
      return peripheral_error;
    }
    PeripheralControlInfo req{};
    std::memcpy(&req, output, sizeof(req));
    PeripheralControlInfo info{};
    if (!ssc_fill_control_info(req.index, &info)) {
      return peripheral_error;
    }
    std::memcpy(output, &info, sizeof(info));
    *output_size = sizeof(info);
    return peripheral_ok;
  }
  if (query_id == PERIPHERAL_QUERY_CONTROL_VALUE) {
    if (output == nullptr) {
      *output_size = sizeof(PeripheralControlValue);
      return peripheral_ok;
    }
    if (*output_size < sizeof(PeripheralControlValue)) {
      *output_size = sizeof(PeripheralControlValue);
      return peripheral_error;
    }
    PeripheralControlValue req{};
    std::memcpy(&req, output, sizeof(req));
    PeripheralControlValue val{};
    if (!ssc_fill_control_value(card, req.index, &val)) {
      return peripheral_error;
    }
    std::memcpy(output, &val, sizeof(val));
    *output_size = sizeof(val);
    return peripheral_ok;
  }
  return peripheral_incompatible;
}

auto super_serial_abi_save_state(void* instance, void* state_buffer,
                                 size_t* buffer_size) -> PeripheralStatus {
  if (buffer_size == nullptr) {
    return peripheral_error;
  }
  constexpr size_t required_size = sizeof(SuperSerialSaveState);
  if (state_buffer == nullptr) {
    *buffer_size = required_size;
    return peripheral_ok;
  }
  if (instance == nullptr || *buffer_size < required_size) {
    return peripheral_error;
  }

  const auto* card = static_cast<const SuperSerialCard*>(instance);
  SuperSerialSaveState state{};
  state.version = SUPER_SERIAL_STATE_VERSION;
  state.struct_size = static_cast<uint32_t>(required_size);
  state.control_byte = card->acia.control;
  state.command_byte = card->acia.command;
  state.is_irq_pending = card->acia.irq ? 1 : 0;
  state.status_latches = card->acia.status_latches;
  state.receive_data = card->acia.receive_data;
  state.transmit_data = card->acia.transmit_data;
  state.shift_data = card->acia.shift_data;
  std::memcpy(state_buffer, &state, required_size);

  *buffer_size = required_size;
  return peripheral_ok;
}

// The slot buffer is sized for the biggest card, so the frame's own
// struct_size says how much to read. The switches are not in the frame and
// keep what the frontend set.
auto super_serial_abi_load_state(void* instance, const void* state_buffer,
                                 size_t buffer_size) -> PeripheralStatus {
  constexpr size_t header_size = offsetof(SuperSerialSaveState, rx_count);
  if (instance == nullptr || state_buffer == nullptr ||
      buffer_size < header_size) {
    return peripheral_error;
  }
  SuperSerialSaveState state{};
  std::memcpy(&state, state_buffer, header_size);
  if (state.struct_size != sizeof(state) || buffer_size < state.struct_size) {
    return peripheral_error;
  }
  if (state.version != SUPER_SERIAL_STATE_VERSION) {
    return peripheral_error;
  }
  std::memcpy(&state, state_buffer, state.struct_size);
  if ((state.status_latches & acia_latch::reserved) != 0) {
    return peripheral_error;
  }

  auto* card = static_cast<SuperSerialCard*>(instance);
  const uint64_t now = card->host->GetCycles();
  acia_reset(&card->acia, now);
  card->acia.control = state.control_byte;
  card->acia.command = state.command_byte;
  card->acia.irq = state.is_irq_pending != 0;
  card->acia.status_latches = state.status_latches;
  card->acia.receive_data = state.receive_data;
  card->acia.transmit_data = state.transmit_data;
  card->acia.shift_data = state.shift_data;
  acia_restart(&card->acia, now);
  acia_set_lines(&card->acia, host_lines(card), now);
  send_line(card);
  follow_irq(card);
  card->host->ScheduleEvent(card, acia_next_event(&card->acia));
  return peripheral_ok;
}

}  // namespace

static Peripheral super_serial_peripheral = {
    .abi_version = LINAPPLE_ABI_VERSION,
    .id = "linapple.ssc",
    .name = "Super Serial Card",
    .description =
        "Apple II Super Serial Card (Installation and Operating Manual, 1981)",
    .author = "LinApple Contributors",
    .version = VERSIONSTRING,
    .compatible_slots = PERIPHERAL_MASK_EXPANSION,
    .default_slot = 2,
    .init = super_serial_abi_init,
    .reset = super_serial_abi_reset,
    .shutdown = super_serial_abi_shutdown,
    .think = super_serial_abi_think,
    .on_vblank = nullptr,
    .save_state = super_serial_abi_save_state,
    .load_state = super_serial_abi_load_state,
    .command = super_serial_abi_command,
    .query = super_serial_abi_query,
};

// Peripheral registry requires non-const pointer.
auto super_serial_get_descriptor() -> Peripheral* {
  return &super_serial_peripheral;
}

PERIPHERAL_REGISTER(super_serial_peripheral)
