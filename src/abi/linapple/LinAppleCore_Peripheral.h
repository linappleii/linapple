// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI peripheral introspection and byte-sink
   interface. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "linapple/LinAppleCore_Types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_peripheral_id_max = 64,
  linapple_peripheral_name_max = 64,
  linapple_peripheral_desc_max = 160,
  linapple_peripheral_author_max = 64,
  linapple_peripheral_version_max = 32,
  linapple_peripheral_path_max = 260,
};

/* Read-only metadata snapshot for a registered peripheral (built-in or
   dynamically loaded plugin). */
typedef struct LinapplePeripheralInfo {
  int abi_version;
  uint8_t compatible_slots;
  int8_t default_slot;
  uint8_t is_plugin;
  uint8_t reserved;
  char id[linapple_peripheral_id_max];
  char name[linapple_peripheral_name_max];
  char description[linapple_peripheral_desc_max];
  char author[linapple_peripheral_author_max];
  char version[linapple_peripheral_version_max];
  char plugin_path[linapple_peripheral_path_max];
} LinapplePeripheralInfo;

/* Identifies one active peripheral instance mounted in a slot (0..7). Slot 0
   may hold multiple internal devices concurrently; expansion slots 1..7 hold
   at most one card each. */
typedef struct LinappleSlotDeviceInfo {
  int32_t slot;
  char id[linapple_peripheral_id_max];
  char name[linapple_peripheral_name_max];
} LinappleSlotDeviceInfo;

typedef enum {
  linapple_sink_none = 0,
  linapple_sink_printer = 1,
  linapple_sink_serial = 2,
} LinappleSinkKind;

typedef enum {
  linapple_serial_parity_none = 0,
  linapple_serial_parity_odd,
  linapple_serial_parity_even,
  linapple_serial_parity_mark,
  linapple_serial_parity_space,
} LinappleSerialParity;

typedef struct LinappleSerialLine {
  uint32_t baud;
  uint8_t data_bits;
  uint8_t parity;
  uint8_t stop_half_bits;
  uint8_t dtr;
  uint8_t rts;
  uint8_t brk;
  uint8_t padding[2];
} LinappleSerialLine;

/* Frontend vtable behind HostInterface's byte-sink members. Tokens held by
   cards stay valid across sink replacement; linapple_shutdown() closes all
   open slots through the active sink before returning. */
typedef struct ByteSink {
  void (*open)(void* ctx, int slot, int32_t kind);
  void (*write)(void* ctx, int slot, uint8_t byte);
  bool (*ready)(void* ctx, int slot);
  void (*close)(void* ctx, int slot);
  void (*tick)(void* ctx);
  bool (*read)(void* ctx, int slot, uint8_t* byte);
  void (*set_line)(void* ctx, int slot, const LinappleSerialLine* line);
  bool (*get_lines)(void* ctx, int slot, uint8_t* lines);
} ByteSink;

typedef struct ByteSinkBinding {
  const ByteSink* vtable;
  void* ctx;
} ByteSinkBinding;

/* Installs the host byte sink and returns the previous binding. Passing NULL
   uninstalls the sink cleanly. */
ByteSinkBinding linapple_set_byte_sink(const ByteSink* vtable, void* ctx);

/* Returns the active LinappleSinkKind for expansion slot 1..7, or 0 if none
   is open or slot is outside 1..7. */
int32_t linapple_sink_slot_kind(int slot);

/* Registered peripheral catalog (built-ins + loaded plugins). */
size_t linapple_peripheral_count(void);
LinappleStatus linapple_peripheral_get_info(size_t index,
                                            LinapplePeripheralInfo* out);
LinappleStatus linapple_peripheral_find_info(const char* name_or_id,
                                             LinapplePeripheralInfo* out);

/* Active mounted peripheral instances across all slots (0..7). */
size_t linapple_peripheral_active_count(void);
LinappleStatus linapple_peripheral_get_active(size_t index,
                                              LinappleSlotDeviceInfo* out);

/* First slot holding peripheral_id (0..7), or -1 if not mounted. */
int linapple_peripheral_slot_of(const char* peripheral_id);
bool linapple_peripheral_present(int slot, const char* peripheral_id);

/* Copies the descriptor ID of the card mounted in expansion slot 1..7 into out
   and, when out_required is not NULL, stores the bytes it needs, NUL included.
   Returns linapple_err_invalid_argument for slots outside 1..7,
   linapple_err_not_found if empty, or linapple_err_buffer_too_small if out is
   too small. */
LinappleStatus linapple_peripheral_get_slot_id(int slot, LinappleStringBuf out,
                                               size_t* out_required);

/* Returns true if slot 0..7 reported hardware activity since the last poll. */
bool linapple_peripheral_poll_activity(int slot);

/* Runs every card's reset entry, as the bus RESET line does, without
   touching the CPU or memory. linapple_reset_hard includes it and
   linapple_reset_soft does not. */
void linapple_peripheral_reset_all(void);

/* Applies DIP switch banks (SW1, SW2) to a Super Serial Card in slot 1..7. */
LinappleStatus linapple_serial_set_switches(int slot, uint8_t sw1, uint8_t sw2);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
