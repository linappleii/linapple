// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "apple2/peripherals/Peripheral_Types.h"

// NOLINTBEGIN(modernize-use-using, cppcoreguidelines-macro-usage, modernize-use-trailing-return-type, readability-identifier-naming, readability-redundant-declaration)

#ifdef __cplusplus
extern "C" {
#endif

enum {
  LINAPPLE_ABI_VERSION = 1,
  PERIPHERAL_CMD_MAX_DATA = 512,
  PERIPHERAL_MASK_INTERNAL = 0x01,
  PERIPHERAL_MASK_EXPANSION = 0xFE,
};

typedef uint8_t (*PeripheralIOHandler)(void* instance, uint16_t pc,
                                       uint16_t addr, uint8_t write,
                                       uint8_t val, uint32_t executed_cycles);

typedef PeripheralIOHandler PeripheralIoHandler;

// A device that is strobed but never drives the data bus. It needs no address,
// write flag, data byte, or cycle count: the bridge has already brought the
// cumulative cycle count up to the current instruction, so GetCycles() inside
// the handler is exact. executed_cycles is what a handler that answers a read
// with the floating bus cannot do without, because the byte the bus holds is
// whatever the video scanner is fetching on that very cycle.
typedef void (*PeripheralStrobeHandler)(void* instance);

typedef struct {
  void (*Log)(void* instance, PeripheralLogLevel level, const char* fmt, ...);
  void (*AssertIrq)(int slot, bool assert);
  void (*RegisterIO)(int slot, PeripheralIOHandler readC0,
                     PeripheralIOHandler writeC0, PeripheralIOHandler readCx,
                     PeripheralIOHandler writeCx);
  // The host copies the page out, so a card hands over its ROM image as the
  // constant it is. It may be called again at any time: a card whose PROM
  // presents different bytes while it waits registers the other image, and
  // the 6502 sees it on its next fetch from the page. The expansion ROM, the
  // 2 KiB at $C800-$CFFF, is only ever read by the host and so constant too.
  void (*RegisterCxROM)(int slot, const uint8_t* rom_ptr);
  void (*RegisterExpansionROM)(int slot, const uint8_t* rom_ptr);
  void (*RegisterDirectIO)(void* instance, uint16_t addr,
                           PeripheralIOHandler read, PeripheralIOHandler write);
  void (*RegisterDirectIOStrobe)(void* instance, uint16_t addr,
                                 PeripheralStrobeHandler on_strobe);
  uint8_t* (*get_mem_ptr)(uint16_t addr);
  uint64_t (*GetCycles)(void);
  double (*GetClockHz)(void);
  bool (*GetConfig)(const char* section, const char* key, char* buffer,
                    size_t buffer_size);
  void (*SetConfig)(const char* section, const char* key, const char* value);
  void (*NotifyStatusChanged)(int slot);
  void (*NotifyActivityChanged)(int slot, bool active);
  void (*AudioPushChannels)(void* instance, const float* const* channel_buffers,
                            size_t num_channels, size_t num_samples);
  void (*ResetSystem)(void* instance);
  // The host fills all four with NULL; printer and serial cards stream
  // through the sink members. They keep their place so every later member
  // keeps the offset a prebuilt plugin expects.
  void (*PrinterPutChar)(void* instance, uint8_t c);
  uint8_t (*PrinterGetStatus)(void* instance);
  void (*SerialTransmitByte)(void* instance, uint8_t byte);
  void (*SerialUpdateState)(void* instance, uint32_t baud, uint32_t bits,
                            int parity, int stop);
  // The byte an undriven data bus holds is whatever the video scanner is
  // fetching on that cycle, so a card that answers a read without driving the
  // bus has to ask the motherboard what is on it. Appended last: a prebuilt
  // plugin compiled against an older header still finds every member it knows
  // at the offset it expects.
  uint8_t (*ReadFloatingBus)(uint32_t executed_cycles);
  // Optional host clock provider for RTC peripherals.
  bool (*GetLocalTime)(HostLocalTime* out);
  // A card that emits a byte stream has nowhere of its own to put it: files
  // and their paths belong to the frontend. The host hands out one token per
  // slot and kind and takes the bytes back through it. The token is minted at
  // init, whether or not a sink is attached yet, and stays valid while the
  // frontend attaches, replaces or removes its sink; NULL comes back only for
  // a slot outside 1..7, an unknown kind, or a slot already open under another
  // kind. SinkReady is a state query and never a system call, so a card may
  // poll it on every access: the sink is ready until a write fails to open or
  // write its destination, whereupon that byte is dropped, the failure is
  // logged once, and the sink stays not ready until the host's own retry
  // recovers it, logged once too. With nothing attached on the host side a
  // write is dropped and the sink is not ready, like a printer switched off; a
  // NULL token is answered the same way. Appended last for the same reason as
  // ReadFloatingBus.
  void* (*SinkOpen)(void* instance, int slot, int32_t kind);
  void (*SinkWrite)(void* sink, uint8_t byte);
  bool (*SinkReady)(void* sink);
  void (*SinkClose)(void* sink);
  // SinkRead is a pull, true with the next received byte; a card asks only
  // when its receiver can take one, so the host never decides what an overrun
  // is. SinkSetLine's last format is replayed to a device attached later.
  // SinkGetLines fills bit 0 CTS, bit 1 DSR, bit 2 DCD, 1 = asserted; false
  // with nothing written when there is nothing to ask, and what an
  // unconnected line reads is then the card's to say, since the pull-ups are
  // on the card. A NULL token, no sink or a sink without the member reads as
  // no byte, ignored, false. On a serial token SinkReady means the device is
  // open.
  bool (*SinkRead)(void* sink, uint8_t* byte);
  void (*SinkSetLine)(void* sink, const PeripheralSerialLine* line);
  bool (*SinkGetLines)(void* sink, uint8_t* lines);
  // think(instance, 0) is called within one instruction of at_cycle, as
  // GetCycles counts it (7 cycles, or 14 when an interrupt is taken at that
  // boundary). One event per instance; a later call replaces it and 0
  // cancels, cycle 0 being the power-on cycle. Valid once init has returned,
  // since the host stores the instance only then and cannot match an earlier
  // call. A woken think cannot tell a wake from a command drain's think, so a
  // card keeps time by GetCycles, never by think's argument; it may not call
  // peripheral_unregister. An event due inside a frame's last slice is
  // serviced at the next frame's first pass; the debugger's single step
  // services nothing.
  void (*ScheduleEvent)(void* instance, uint64_t at_cycle);
  // A //e's auto-repeat is clocked by television scans (Sather, Understanding
  // the Apple IIe, 2-17, 3-18): 262 or 312 lines of 65 cycles by IOU variant,
  // never the host's speed. Both appended last, as ReadFloatingBus was.
  PeripheralMachine (*GetMachine)(void);
  uint32_t (*GetFrameCycles)(void);
} HostInterface;

// Forward declaration
struct Peripheral;

typedef struct Peripheral {
  int abi_version;
  const char* id;           // Namespaced ID (e.g. "linapple.disk_ii")
  const char* name;         // Human readable name
  const char* description;  // Short summary
  const char* author;       // Implementation author
  const char* version;      // Implementation version
  uint8_t compatible_slots;
  int8_t default_slot;  // Preferred slot (1-7), 0 for internal, or -1 for any
  void* (*init)(int slot, HostInterface* host);
  void (*reset)(void* instance);
  void (*shutdown)(void* instance);
  void (*think)(void* instance, uint32_t cycles);
  void (*on_vblank)(void* instance, bool vblank);
  PeripheralStatus (*save_state)(void* instance, void* buffer, size_t* size);
  PeripheralStatus (*load_state)(void* instance, const void* buffer,
                                   size_t size);
  PeripheralStatus (*command)(void* instance, uint32_t cmd_id,
                                const void* data, size_t size);
  PeripheralStatus (*query)(void* instance, uint32_t cmd_id, void* out,
                              size_t* out_size);
} Peripheral;

// Export probe symbol for dynamic plugins.
#define PERIPHERAL_EXPORT __attribute__((visibility("default")))

#ifdef BUILD_SHARED_PERIPHERAL
#ifdef __cplusplus
#define PERIPHERAL_REGISTER(peripheral_struct)                    \
  extern "C" {                                                    \
  PERIPHERAL_EXPORT Peripheral linapple_peripheral_descriptor = \
      peripheral_struct;                                          \
  }
#else
#define PERIPHERAL_REGISTER(peripheral_struct)                    \
  PERIPHERAL_EXPORT Peripheral linapple_peripheral_descriptor = \
      peripheral_struct;
#endif
#else
#ifdef __cplusplus
#define PERIPHERAL_REGISTER(peripheral_struct)             \
  namespace {                                              \
  struct PeripheralRegistration_##peripheral_struct {      \
    PeripheralRegistration_##peripheral_struct() noexcept { \
      peripheral_register_builtin(&(peripheral_struct));   \
    }                                                      \
  } registration_##peripheral_struct;                      \
  }
#else
#define PERIPHERAL_REGISTER(peripheral_struct)                              \
  __attribute__((constructor)) static void Register_##peripheral_struct() { \
    peripheral_register_builtin(&(peripheral_struct));                      \
  }
#endif
#endif

#define EXPORT_PERIPHERAL(peripheral_struct) \
  PERIPHERAL_REGISTER(peripheral_struct)

int peripheral_register(Peripheral* api, int slot);
void peripheral_register_builtin(Peripheral* api);
int peripheral_unregister(int slot);
PeripheralStatus peripheral_command(int slot, uint32_t cmd_id,
                                      const void* data, size_t size);
PeripheralStatus peripheral_query(int slot, uint32_t cmd_id, void* out,
                                    size_t* out_size);
// Send command to specific peripheral by descriptor ID (must call on emu
// thread).
PeripheralStatus peripheral_command_by_id(int slot, const char* peripheral_id,
                                            uint32_t cmd_id, const void* data,
                                            size_t size);
PeripheralStatus peripheral_query_by_id(int slot, const char* peripheral_id,
                                          uint32_t cmd_id, void* out,
                                          size_t* out_size);
int32_t peripheral_command_sync(int slot, const char* peripheral_id,
                                uint32_t cmd_id, const void* data, size_t size,
                                int32_t* out_result);
bool peripheral_present(int slot, const char* peripheral_id);
// The lowest slot holding a card with this descriptor id, -1 when none does.
// A frontend asks once at start instead of naming a slot of its own.
int peripheral_slot_of(const char* peripheral_id);
// True when the slot's card reported activity since the last poll. The bit
// clears on the read, so a frame loop polling once a frame sees a burst that
// started and ended inside the frame; peripheral_is_any_active still answers
// for the level. False for a slot outside the table.
bool peripheral_activity_poll(int slot);
void peripheral_save_state(int slot, void* buffer, size_t* size);
// peripheral_incompatible for an empty slot or a card that keeps no state,
// so a refused frame is told apart from one nobody was there to take.
PeripheralStatus peripheral_load_state(int slot, const void* buffer,
                                         size_t size);
void peripheral_save_state_by_name(int slot, const char* name, void* buffer,
                                   size_t* size);
void peripheral_load_state_by_name(int slot, const char* name,
                                   const void* buffer, size_t size);
void peripheral_get_manifest(void* manifest);
bool peripheral_verify_manifest(const void* manifest);

void peripheral_manager_init(void);
void peripheral_manager_reset(void);
void peripheral_manager_shutdown(void);
void peripheral_manager_think(uint32_t cycles);

// UINT64_MAX when no card asked to be woken; the pass wakes each due card
// once, in slot order, at every slice boundary.
uint64_t peripheral_next_event_cycle(void);
void peripheral_service_events(uint64_t now);
void peripheral_manager_on_vblank(bool vblank);
bool peripheral_is_any_active(void);

#ifdef __cplusplus
}
#endif

// NOLINTEND(modernize-use-using, cppcoreguidelines-macro-usage, modernize-use-trailing-return-type, readability-identifier-naming, readability-redundant-declaration)
