// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// NOLINTBEGIN(modernize-use-using)

typedef enum {
  peripheral_ok = 0,
  peripheral_error = -1,
  peripheral_incompatible = -2,
  peripheral_busy = -3,
  /* Gives the enum the range of int32_t, so a command() answering a generic
     interface command can return that interface's error enum through it. */
  peripheral_status_int32_max = 0x7fffffff,
} PeripheralStatus;

typedef enum {
  log_debug = 0,
  log_info,
  log_warn,
  log_error,
} PeripheralLogLevel;

// What a byte stream leaving a card is for. The host names its destination by
// slot and kind, so two printer cards get two destinations.
typedef enum {
  peripheral_sink_none = 0,
  peripheral_sink_printer = 1,
  peripheral_sink_serial = 2,
} PeripheralSinkKind;

typedef enum {
  peripheral_serial_parity_none = 0,
  peripheral_serial_parity_odd,
  peripheral_serial_parity_even,
  peripheral_serial_parity_mark,
  peripheral_serial_parity_space,
} PeripheralSerialParity;

// baud 0 means the card has selected no clock; stop_half_bits is 2, 3 or 4 so
// 1.5 stop bits are exact; dtr, rts and brk are 1 = asserted, as the kernel's
// TIOCM_DTR and TIOCM_RTS are.
typedef struct {
  uint32_t baud;
  uint8_t data_bits;
  uint8_t parity;
  uint8_t stop_half_bits;
  uint8_t dtr;
  uint8_t rts;
  uint8_t brk;
  uint8_t padding[2];
} PeripheralSerialLine;

// The II's keyboard encoder is on the keyboard (Apple II Reference Manual
// 1979, p. 102), the //e's on the main board (IIe Technical Reference Manual,
// p. 187), so a card behind the same addresses has to be told which it is in.
// Clones of the II Plus ROM are apple2_plus; every //e variant is apple2e.
typedef enum {
  peripheral_machine_apple2 = 0,
  peripheral_machine_apple2_plus = 1,
  peripheral_machine_apple2e = 2,
} PeripheralMachine;

enum IrqSrc {
  is_6522 = 0,
  is_speech,
  is_ssc,
  is_mouse,
  is_slot1,
  is_slot2,
  is_slot3,
  is_slot4,
  is_slot5,
  is_slot6,
  is_slot7,
};

/* Host local time provided to peripheral cards; unix_seconds provides UTC
   instant. Kept 24 bytes on every target: 32-bit x86 aligns int64_t to 4 bytes,
   so reserved pads 20 -> 24 there. */
typedef struct {
  int64_t unix_seconds;
  int32_t utc_offset_seconds;
  uint16_t year;
  uint8_t month;        /* 1..12 */
  uint8_t day_of_month; /* 1..31 */
  uint8_t weekday;      /* 0 = Sunday .. 6 = Saturday */
  uint8_t hour;         /* 0..23 */
  uint8_t minute;       /* 0..59 */
  uint8_t second;       /* 0..59 */
  uint32_t reserved;
} HostLocalTime;

#ifdef __cplusplus
}
#endif

// NOLINTEND(modernize-use-using)
