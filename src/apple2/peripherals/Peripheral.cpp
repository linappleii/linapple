// SPDX-License-Identifier: GPL-2.0-only
#include "apple2/peripherals/Peripheral.h"

// Central peripheral dispatch manager, slot memory map bridging, and C variadic
// host callbacks
// NOLINTBEGIN(misc-include-cleaner)
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <vector>

#include "apple2/Apple2Types.h"
#include "apple2/CPU.h"
#include "apple2/Memory.h"
#include "apple2/SnapshotTypes.h"
#include "apple2/peripherals/Peripheral_Audio.h"
#include "apple2/peripherals/Peripheral_Internal.h"
#include "core/CoreState.h"
#include "core/DomainPrimitives.h"
#include "core/LinAppleCore.h"
#include "core/Log.h"
#include "core/Registry.h"
#include "core/Util_Text.h"

auto peripheral_get_builtin_registry() -> std::vector<Peripheral*>& {
  static std::vector<Peripheral*> registry;
  return registry;
}

static auto builtin_id(const Peripheral* p) -> const char* {
  return (p != nullptr && p->id != nullptr) ? p->id : "";
}

auto peripheral_register_builtin(Peripheral* api) -> void {
  if (api == nullptr) {
    return;
  }
  // Static initialisers fill this registry in an order the language leaves
  // unspecified, and the first card to register an address is the one that
  // answers it. Sorting by id where the registry is filled gives every walk of
  // it, and so every machine built from it, the same order. The direction is
  // not a free choice: the snapshot manifest names each slot's front device,
  // and readers built before the sort compare that name with their own front
  // device, which for slot 0 was the speaker in every static build. Ids
  // descend so that the speaker stays in front and those readers still load
  // the files this build writes.
  auto& registry = peripheral_get_builtin_registry();
  const auto position =
      std::lower_bound(registry.begin(), registry.end(), api,
                       [](const Peripheral* a, const Peripheral* b) -> bool {
                         return strcmp(builtin_id(a), builtin_id(b)) > 0;
                       });
  registry.insert(position, api);
}

// --- Internal Types ---

// The ABI's 0 cancels and maps to this, so cycle 0 itself is never scheduled.
static constexpr uint64_t no_event = UINT64_MAX;

namespace {
struct ActivePeripheral {
  Peripheral* api = nullptr;
  void* instance = nullptr;
  int slot = 0;
  PeripheralIOHandler read_c0 = nullptr;
  PeripheralIOHandler write_c0 = nullptr;
  PeripheralIOHandler read_cx = nullptr;
  PeripheralIOHandler write_cx = nullptr;
  const uint8_t* expansion_rom = nullptr;
  uint64_t event_cycle = no_event;
};

struct DirectIoHandler {
  uint16_t addr;
  PeripheralIOHandler read;
  PeripheralIOHandler write;
  // Strobe entries share this table so that shutdown paths which walk it by
  // instance cannot leave a dead peripheral reachable through a strobe.
  PeripheralStrobeHandler on_strobe;
  void* instance;
};
}  // namespace

static std::array<std::vector<ActivePeripheral>, num_slots> active_peripherals;
static std::array<bool, num_slots> peripheral_activity_state;
// Set when a card reports activity and cleared by the frontend's poll, so a
// burst that starts and ends between two polls still shows on the next one.
static std::array<bool, num_slots> peripheral_activity_seen;
// Cached so the frame loop compares one number per slice.
static uint64_t next_event_cycle = no_event;

// Room for every address the motherboard devices and the shipped cards claim,
// with headroom: a registration past the end is dropped with one log line and
// the address reads as the floating bus from then on.
static constexpr size_t io_direct_count = 128;
static std::array<DirectIoHandler, io_direct_count> direct_io_handlers;
static size_t num_direct_handlers = 0;

static constexpr uint16_t addr_slot_io_base = 0x70;
static constexpr uint16_t addr_slot_shift = 4;
static constexpr uint16_t addr_slot_rom_shift = 8;
static constexpr uint16_t addr_slot_rom_mask = 0x07;

// --- Bridge Functions ---

static auto slot_read_c0_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  int slot = (addr & addr_slot_io_base) >> addr_slot_shift;
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    if (ap.read_c0 != nullptr) {
      try {
        return ap.read_c0(ap.instance, pc, addr, write, d, executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in slot %d read_c0: %s\n", slot, e.what());
      } catch (...) {
        Logger::error("Unknown exception in slot %d read_c0\n", slot);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

static auto slot_write_c0_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                 uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  int slot = (addr & addr_slot_io_base) >> addr_slot_shift;
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    if (ap.write_c0 != nullptr) {
      try {
        return ap.write_c0(ap.instance, pc, addr, write, d, executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in slot %d write_c0: %s\n", slot, e.what());
      } catch (...) {
        Logger::error("Unknown exception in slot %d write_c0\n", slot);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

static auto slot_read_cx_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  int slot = (addr >> addr_slot_rom_shift) & addr_slot_rom_mask;
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    if (ap.read_cx != nullptr) {
      try {
        return ap.read_cx(ap.instance, pc, addr, write, d, executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in slot %d read_cx: %s\n", slot, e.what());
      } catch (...) {
        Logger::error("Unknown exception in slot %d read_cx\n", slot);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

static auto slot_write_cx_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                 uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  int slot = (addr >> addr_slot_rom_shift) & addr_slot_rom_mask;
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    if (ap.write_cx != nullptr) {
      try {
        return ap.write_cx(ap.instance, pc, addr, write, d, executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in slot %d write_cx: %s\n", slot, e.what());
      } catch (...) {
        Logger::error("Unknown exception in slot %d write_cx\n", slot);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

static auto dispatch_direct_io_strobe(uint16_t addr) -> bool {
  for (size_t i = 0; i < num_direct_handlers; ++i) {
    if (direct_io_handlers.at(i).addr == addr &&
        direct_io_handlers.at(i).on_strobe != nullptr) {
      try {
        direct_io_handlers.at(i).on_strobe(direct_io_handlers.at(i).instance);
      } catch (const std::exception& e) {
        Logger::error("Exception in direct IO strobe at $%04X: %s\n", addr,
                      e.what());
      } catch (...) {
        Logger::error("Unknown exception in direct IO strobe at $%04X\n", addr);
      }
      return true;
    }
  }
  return false;
}

static auto direct_io_read_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                  uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  if (dispatch_direct_io_strobe(addr)) {
    return io_null(pc, addr, write, d, executed_cycles);
  }
  for (size_t i = 0; i < num_direct_handlers; ++i) {
    if (direct_io_handlers.at(i).addr == addr &&
        direct_io_handlers.at(i).read != nullptr) {
      try {
        return direct_io_handlers.at(i).read(direct_io_handlers.at(i).instance,
                                             pc, addr, write, d,
                                             executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in direct IO read at $%04X: %s\n", addr,
                      e.what());
      } catch (...) {
        Logger::error("Unknown exception in direct IO read at $%04X\n", addr);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

static auto direct_io_write_bridge(uint16_t pc, uint16_t addr, uint8_t write,
                                   uint8_t d, uint32_t executed_cycles)
    -> uint8_t {
  cpu_calc_cycles(executed_cycles);
  if (dispatch_direct_io_strobe(addr)) {
    return io_null(pc, addr, write, d, executed_cycles);
  }
  for (size_t i = 0; i < num_direct_handlers; ++i) {
    if (direct_io_handlers.at(i).addr == addr &&
        direct_io_handlers.at(i).write != nullptr) {
      try {
        return direct_io_handlers.at(i).write(direct_io_handlers.at(i).instance,
                                              pc, addr, write, d,
                                              executed_cycles);
      } catch (const std::exception& e) {
        Logger::error("Exception in direct IO write at $%04X: %s\n", addr,
                      e.what());
      } catch (...) {
        Logger::error("Unknown exception in direct IO write at $%04X\n", addr);
      }
    }
  }
  return io_null(pc, addr, write, d, executed_cycles);
}

// --- Host Interface Implementation ---

static auto host_log(void* instance, PeripheralLogLevel level, const char* fmt,
                     ...) -> void {
  (void)instance;
  if (fmt == nullptr) {
    return;
  }
  LogLevel mapped = LogLevel::perf;
  switch (level) {
    case log_info:
      mapped = LogLevel::info;
      break;
    case log_warn:
      mapped = LogLevel::warning;
      break;
    case log_error:
      mapped = LogLevel::error;
      break;
    case log_debug:
    default:
      break;
  }

  va_list args;
  va_start(args, fmt);
  Logger::log_message_v(mapped, fmt, args);
  va_end(args);
}

static auto host_assert_irq(int slot, bool assert) -> void {
  if (slot < 1 || slot > 7) {
    return;
  }
  auto src = static_cast<IrqSrc>(is_slot1 + slot - 1);
  if (assert) {
    cpu_irq_assert(src);
  } else {
    cpu_irq_deassert(src);
  }
}

static auto host_register_io(int slot, PeripheralIOHandler read_c0,
                             PeripheralIOHandler write_c0,
                             PeripheralIOHandler read_cx,
                             PeripheralIOHandler write_cx) -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return;
  }
  auto& slot_peripherals = active_peripherals.at(static_cast<size_t>(slot));
  if (slot_peripherals.empty()) {
    return;
  }

  ActivePeripheral& ap = slot_peripherals.back();
  ap.read_c0 = read_c0;
  ap.write_c0 = write_c0;
  ap.read_cx = read_cx;
  ap.write_cx = write_cx;

  register_io_handler(
      static_cast<uint32_t>(slot), read_c0 ? slot_read_c0_bridge : nullptr,
      write_c0 ? slot_write_c0_bridge : nullptr,
      read_cx ? slot_read_cx_bridge : nullptr,
      write_cx ? slot_write_cx_bridge : nullptr, ap.instance, ap.expansion_rom);
}

static constexpr int min_slot_with_rom = 1;
static constexpr int max_slot_with_rom = 7;
static constexpr size_t cxrom_slot_size = 256;

static auto host_register_cx_rom(int slot, const uint8_t* rom_ptr) -> void {
  if (slot < min_slot_with_rom || slot > max_slot_with_rom ||
      rom_ptr == nullptr) {
    return;
  }
  uint8_t* cxrom = mem_get_cx_rom_peripheral();
  if (cxrom != nullptr) {
    memcpy(cxrom + (static_cast<uint16_t>(slot) << addr_slot_rom_shift),
           rom_ptr, cxrom_slot_size);
    // A card may re-register while the machine runs, and the 6502 fetches
    // from a live copy of the page, so that copy follows the store.
    mem_refresh_cx_page(slot);
  }
}

static auto host_register_expansion_rom(int slot, const uint8_t* rom_ptr)
    -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return;
  }
  auto& slot_peripherals = active_peripherals.at(static_cast<size_t>(slot));
  if (slot_peripherals.empty()) {
    return;
  }

  ActivePeripheral& ap = slot_peripherals.back();
  ap.expansion_rom = rom_ptr;
  register_io_handler(static_cast<uint32_t>(slot),
                      ap.read_c0 ? slot_read_c0_bridge : nullptr,
                      ap.write_c0 ? slot_write_c0_bridge : nullptr,
                      ap.read_cx ? slot_read_cx_bridge : nullptr,
                      ap.write_cx ? slot_write_cx_bridge : nullptr, ap.instance,
                      ap.expansion_rom);
}

static auto host_register_direct_io(void* instance, uint16_t addr,
                                    PeripheralIOHandler read,
                                    PeripheralIOHandler write) -> void {
  if (num_direct_handlers >= io_direct_count) {
    Logger::error("Too many direct IO handlers registered!\n");
    return;
  }

  direct_io_handlers.at(num_direct_handlers) = {
      addr, read, write, nullptr, instance,
  };
  num_direct_handlers++;

  register_direct_io_handler(addr, read ? direct_io_read_bridge : nullptr,
                             write ? direct_io_write_bridge : nullptr,
                             instance);
}

static auto host_register_direct_io_strobe(void* instance, uint16_t addr,
                                           PeripheralStrobeHandler on_strobe)
    -> void {
  if (num_direct_handlers >= io_direct_count) {
    Logger::error("Too many direct IO handlers registered!\n");
    return;
  }

  direct_io_handlers.at(num_direct_handlers) = {
      addr, nullptr, nullptr, on_strobe, instance,
  };
  num_direct_handlers++;

  // Any access toggles the flip-flop on real hardware, so read and write get
  // the same bridge.
  register_direct_io_handler(addr, direct_io_read_bridge,
                             direct_io_write_bridge, instance);
}

static auto host_get_mem_ptr(uint16_t addr) -> uint8_t* {
  return get_mem_ptr(addr);
}

static auto host_get_cycles() -> uint64_t {
  return cpu_get_cumulative_cycles();
}

static auto host_get_clock_hz() -> double { return current_clk_6502; }

static auto host_get_machine() -> PeripheralMachine {
  if ((current_apple2_type & apple2e_mask) != 0) {
    return peripheral_machine_apple2e;
  }
  return current_apple2_type == A2TYPE_APPLE2 ? peripheral_machine_apple2
                                              : peripheral_machine_apple2_plus;
}

// The scanner's frame, never linapple_get_frame_cycles(), which scales the run
// quantum by the host's speed setting.
static auto host_get_frame_cycles() -> uint32_t {
  constexpr uint32_t ntsc_frame_cycles = 17030;
  return system_state.clks_per_frame != 0 ? system_state.clks_per_frame
                                          : ntsc_frame_cycles;
}

static auto host_get_config(const char* section, const char* key, char* buffer,
                            size_t buffer_size) -> bool {
  std::string val;
  if (config_load_string(section, key, &val)) {
    if (buffer != nullptr && buffer_size > 0) {
      snprintf(buffer, buffer_size, "%s", val.c_str());
    }
    return true;
  }
  return false;
}

static auto host_set_config(const char* section, const char* key,
                            const char* value) -> void {
  config_save_string(section, key, value);
}

static auto query_audio_info(const Peripheral* api, void* instance,
                             PeripheralAudioInfo* info) -> bool {
  if (api == nullptr || api->query == nullptr) {
    return false;
  }
  size_t out_size = sizeof(*info);
  return api->query(instance, PERIPHERAL_QUERY_AUDIO_INFO, info, &out_size) ==
         peripheral_ok;
}

static auto announce_audio_source(int slot, Peripheral* api, void* instance)
    -> void {
  PeripheralAudioInfo info{};
  if (query_audio_info(api, instance, &info)) {
    frontend_forward_audio_source_register(slot, api->id, &info);
  }
}

// Only what announce_audio_source announced is withdrawn, so a slot with no
// audio source tells the frontend nothing.
static auto withdraw_audio_sources(size_t slot) -> void {
  for (const auto& ap : active_peripherals.at(slot)) {
    PeripheralAudioInfo info{};
    if (query_audio_info(ap.api, ap.instance, &info)) {
      frontend_forward_audio_source_unregister(static_cast<int>(slot),
                                               ap.api->id);
    }
  }
}

static auto announce_audio_source(int slot) -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return;
  }
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    announce_audio_source(slot, ap.api, ap.instance);
  }
}

// Hand the current register callback every source that is already registered.
// The frontends install their audio callbacks well after
// app_controller_initialize has registered the internal peripherals, so a
// subscriber that only hears future registrations hears nothing at all and the
// machine is silent.
auto peripheral_announce_audio_sources() -> void {
  for (int slot = 0; slot < static_cast<int>(num_slots); ++slot) {
    announce_audio_source(slot);
  }
}

static auto host_notify_status_changed(int slot) -> void {
  announce_audio_source(slot);
  frame_refresh_status(static_cast<int>(draw_leds | draw_button_drives));
}

static auto host_notify_activity_changed(int slot, bool active) -> void {
  if (slot >= 0 && slot < static_cast<int>(num_slots)) {
    peripheral_activity_state.at(static_cast<size_t>(slot)) = active;
    if (active) {
      peripheral_activity_seen.at(static_cast<size_t>(slot)) = true;
    }
  }
}

static auto host_audio_push_channels(void* instance,
                                     const float* const* channel_buffers,
                                     size_t num_channels, size_t num_samples)
    -> void {
  if (channel_buffers == nullptr || num_channels == 0 || num_samples == 0 ||
      full_speed) {
    return;
  }
  for (size_t c = 0; c < num_channels; ++c) {
    if (channel_buffers[c] == nullptr) {
      return;
    }
  }

  int slot = 0;
  const char* peripheral_id = nullptr;
  if (instance != nullptr) {
    for (size_t i = 0; i < num_slots; ++i) {
      for (const auto& ap : active_peripherals.at(i)) {
        if (ap.instance == instance) {
          slot = static_cast<int>(i);
          if (ap.api != nullptr) {
            peripheral_id = ap.api->id;
          }
          break;
        }
      }
      if (peripheral_id != nullptr) {
        break;
      }
    }
  }

  frontend_forward_audio_channels(peripheral_id, slot, channel_buffers,
                                  num_channels, num_samples);
}

// A card pulling RESET' resets the whole machine, so the MMU's switches go
// back before the vector fetch exactly as they do for Ctrl-Reset.
static auto host_reset_system(void* instance) -> void {
  (void)instance;
  linapple_reset_soft();
  peripheral_manager_reset();
}

// --- Device events ---

static auto recompute_next_event_cycle() -> void {
  uint64_t next = no_event;
  for (const auto& slot_peripherals : active_peripherals) {
    for (const auto& ap : slot_peripherals) {
      next = std::min(next, ap.event_cycle);
    }
  }
  next_event_cycle = next;
}

static auto clear_all_events() -> void {
  for (auto& slot_peripherals : active_peripherals) {
    for (auto& ap : slot_peripherals) {
      ap.event_cycle = no_event;
    }
  }
  next_event_cycle = no_event;
}

static auto host_schedule_event(void* instance, uint64_t at_cycle) -> void {
  if (instance == nullptr) {
    return;
  }
  for (auto& slot_peripherals : active_peripherals) {
    for (auto& ap : slot_peripherals) {
      if (ap.instance != instance) {
        continue;
      }
      ap.event_cycle = at_cycle == 0 ? no_event : at_cycle;
      recompute_next_event_cycle();
      // A no-op outside a slice: only a schedule from a register access ends
      // the running slice early.
      cpu_limit_cycles(next_event_cycle);
      return;
    }
  }
}

auto peripheral_next_event_cycle() -> uint64_t { return next_event_cycle; }

auto peripheral_service_events(uint64_t now) -> void {
  if (next_event_cycle > now) {
    return;
  }
  // Collected and cleared before any card runs, so a think that re-schedules
  // at or before now waits for the next boundary and the frame completes: one
  // wake per instruction at worst.
  static std::vector<ActivePeripheral*> due;
  due.clear();
  for (auto& slot_peripherals : active_peripherals) {
    for (auto& ap : slot_peripherals) {
      if (ap.event_cycle <= now) {
        ap.event_cycle = no_event;
        due.push_back(&ap);
      }
    }
  }
  for (ActivePeripheral* ap : due) {
    if (ap->api != nullptr && ap->api->think != nullptr) {
      ap->api->think(ap->instance, 0);
    }
  }
  recompute_next_event_cycle();
}

// mem_read_floating_bus is overloaded on an added high-bit argument, so the
// table needs a single-signature thunk to take the address of.
static auto host_read_floating_bus(uint32_t executed_cycles) -> uint8_t {
  return mem_read_floating_bus(executed_cycles);
}

namespace {
struct TimeSourceState {
  LocalTimeProvider provider;
  void* provider_ctx;
  LinappleTimeSourceConfig config;
};
}  // namespace

// Cards read the time on the emulation thread while the frontend sets it from
// its own.
static std::mutex time_source_mutex;
static TimeSourceState time_source_state = {
    nullptr,
    nullptr,
    {linapple_time_source_host, 0, 0, 0},
};

static constexpr int32_t min_utc_offset_seconds = -43200;
static constexpr int32_t max_utc_offset_seconds = 50400;
static constexpr int tm_year_base = 1900;
static constexpr int max_clock_year = UINT16_MAX;
static constexpr int last_second_of_minute = 59;

auto linapple_set_local_time_provider(LocalTimeProvider provider, void* ctx)
    -> void {
  const std::lock_guard<std::mutex> lock(time_source_mutex);
  time_source_state.provider = provider;
  time_source_state.provider_ctx = ctx;
}

static auto checked_add_i64(int64_t a, int64_t b, int64_t* out) -> bool {
  if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) {
    return false;
  }
  *out = a + b;
  return true;
}

static auto to_time_t(int64_t seconds, time_t* out) -> bool {
  const auto narrowed = static_cast<time_t>(seconds);
  if (static_cast<int64_t>(narrowed) != seconds) {
    return false;
  }
  *out = narrowed;
  return true;
}

// HostLocalTime carries the year in 16 bits.
static auto clock_year(const struct tm& tm_val, uint16_t* out) -> bool {
  const int year = tm_val.tm_year + tm_year_base;
  if (year < 0 || year > max_clock_year) {
    return false;
  }
  *out = static_cast<uint16_t>(year);
  return true;
}

static auto fill_local_time_from_utc_epoch(int64_t unix_seconds,
                                           int32_t utc_offset_seconds,
                                           HostLocalTime* out) -> bool {
  int64_t shifted_i64 = 0;
  time_t shifted = 0;
  if (!checked_add_i64(unix_seconds, utc_offset_seconds, &shifted_i64) ||
      !to_time_t(shifted_i64, &shifted)) {
    return false;
  }
  struct tm tm_val{};
  uint16_t year = 0;
  if (gmtime_r(&shifted, &tm_val) == nullptr || !clock_year(tm_val, &year)) {
    return false;
  }
  memset(out, 0, sizeof(*out));
  out->unix_seconds = unix_seconds;
  out->utc_offset_seconds = utc_offset_seconds;
  out->year = year;
  out->month = static_cast<uint8_t>(tm_val.tm_mon + 1);
  out->day_of_month = static_cast<uint8_t>(tm_val.tm_mday);
  out->weekday = static_cast<uint8_t>(tm_val.tm_wday);
  out->hour = static_cast<uint8_t>(tm_val.tm_hour);
  out->minute = static_cast<uint8_t>(tm_val.tm_min);
  out->second = static_cast<uint8_t>(tm_val.tm_sec > last_second_of_minute
                                         ? last_second_of_minute
                                         : tm_val.tm_sec);
  return true;
}

static auto resolve_local_time(const LinappleTimeSourceConfig& config,
                               HostLocalTime* out) -> bool {
  if (config.mode == linapple_time_source_fixed) {
    return fill_local_time_from_utc_epoch(config.fixed_unix_seconds,
                                          config.utc_offset_seconds, out);
  }

  time_t now = time(nullptr);
  if (now == static_cast<time_t>(-1)) {
    return false;
  }
  if (config.mode == linapple_time_source_offset) {
    int64_t shifted = 0;
    if (!checked_add_i64(static_cast<int64_t>(now), config.offset_seconds,
                         &shifted) ||
        !to_time_t(shifted, &now)) {
      return false;
    }
  }
  struct tm local{};
  struct tm utc{};
  uint16_t year = 0;
  if (localtime_r(&now, &local) == nullptr || gmtime_r(&now, &utc) == nullptr ||
      !clock_year(local, &year)) {
    return false;
  }

  // Derive UTC offset portably without BSD/glibc tm_gmtoff.
  utc.tm_isdst = local.tm_isdst;
  const time_t utc_as_local = mktime(&utc);
  if (utc_as_local == static_cast<time_t>(-1)) {
    return false;
  }

  // Zero padding bytes for deterministic comparisons.
  memset(out, 0, sizeof(*out));
  out->unix_seconds = static_cast<int64_t>(now);
  out->utc_offset_seconds = static_cast<int32_t>(now - utc_as_local);
  out->year = year;
  out->month = static_cast<uint8_t>(local.tm_mon + 1);
  out->day_of_month = static_cast<uint8_t>(local.tm_mday);
  out->weekday = static_cast<uint8_t>(local.tm_wday);
  out->hour = static_cast<uint8_t>(local.tm_hour);
  out->minute = static_cast<uint8_t>(local.tm_min);
  // A leap second arrives as tm_sec == 60, which no real-time clock chip can
  // display; it is shown as :59 held for one more second.
  out->second =
      static_cast<uint8_t>(std::min(local.tm_sec, last_second_of_minute));
  return true;
}

auto linapple_time_set_source(const LinappleTimeSourceConfig* config)
    -> LinappleStatus {
  if (config == nullptr) {
    return linapple_err_invalid_argument;
  }
  // Read the C enum field via raw bytes so an out-of-range integer from a C/FFI
  // caller is rejected without triggering a C++ invalid-enum lvalue load (UB).
  int raw_mode = 0;
  static_assert(sizeof(config->mode) == sizeof(raw_mode),
                "LinappleTimeSourceMode must match int size");
  std::memcpy(&raw_mode, &config->mode, sizeof(raw_mode));
  switch (raw_mode) {
    case linapple_time_source_host:
      break;
    case linapple_time_source_fixed:
    case linapple_time_source_offset: {
      if (raw_mode == linapple_time_source_fixed &&
          (config->utc_offset_seconds < min_utc_offset_seconds ||
           config->utc_offset_seconds > max_utc_offset_seconds)) {
        return linapple_err_invalid_argument;
      }
      HostLocalTime probe{};
      if (!resolve_local_time(*config, &probe)) {
        return linapple_err_invalid_argument;
      }
      break;
    }
    default:
      return linapple_err_invalid_argument;
  }
  const std::lock_guard<std::mutex> lock(time_source_mutex);
  time_source_state.config = *config;
  return linapple_ok;
}

auto linapple_time_get_source(LinappleTimeSourceConfig* out) -> LinappleStatus {
  if (out == nullptr) {
    return linapple_err_invalid_argument;
  }
  const std::lock_guard<std::mutex> lock(time_source_mutex);
  *out = time_source_state.config;
  return linapple_ok;
}

static auto host_get_local_time(HostLocalTime* out) -> bool {
  if (out == nullptr) {
    return false;
  }
  TimeSourceState state{};
  {
    const std::lock_guard<std::mutex> lock(time_source_mutex);
    state = time_source_state;
  }
  // Called unlocked so a provider may itself read or set the time source.
  if (state.provider != nullptr) {
    return state.provider(state.provider_ctx, out);
  }
  return resolve_local_time(state.config, out);
}

// --- Byte sink ---

namespace {
struct SinkRecord {
  int slot;
  PeripheralSinkKind kind;
  bool opened;
  // Cards are initialised before the frontend installs its sink, so a format
  // sent before then is kept to replay at the next open.
  bool line_sent;
  PeripheralSerialLine line;
};
}  // namespace

static constexpr size_t sink_slot_count = 7;
static std::array<SinkRecord, sink_slot_count> sink_records{};
static const ByteSink* byte_sink = nullptr;
static void* byte_sink_ctx = nullptr;

// A token is only ever the address of one of the records, so anything else a
// card hands back, NULL included, is refused rather than dereferenced.
static auto sink_record(void* token) -> SinkRecord* {
  if (token == nullptr) {
    return nullptr;
  }
  for (auto& record : sink_records) {
    if (&record == token) {
      return &record;
    }
  }
  return nullptr;
}

static auto sink_close_record(SinkRecord& record) -> void {
  if (!record.opened) {
    return;
  }
  if (byte_sink != nullptr && byte_sink->close != nullptr) {
    byte_sink->close(byte_sink_ctx, record.slot);
  }
  record.opened = false;
}

// Cards mint their tokens at init, before any frontend has installed a sink,
// so a slot is opened on its first use under whatever is installed by then.
static auto sink_attach(SinkRecord& record) -> bool {
  if (byte_sink == nullptr) {
    return false;
  }
  if (!record.opened) {
    if (byte_sink->open != nullptr) {
      byte_sink->open(byte_sink_ctx, record.slot, record.kind);
    }
    record.opened = true;
    if (record.line_sent && byte_sink->set_line != nullptr) {
      byte_sink->set_line(byte_sink_ctx, record.slot, &record.line);
    }
  }
  return true;
}

static auto sink_kind_is_known(int32_t kind) -> bool {
  return kind == peripheral_sink_printer || kind == peripheral_sink_serial;
}

auto linapple_sink_slot_kind(int slot) -> PeripheralSinkKind {
  core::SlotNumber parsed{};
  if (!core::SlotNumber::parse_expansion(slot, &parsed)) {
    return peripheral_sink_none;
  }
  const SinkRecord& record =
      sink_records.at(static_cast<size_t>(parsed.value - 1));
  if (record.slot != parsed.value) {
    return peripheral_sink_none;
  }
  return record.kind;
}

auto linapple_time_get_current(HostLocalTime* out) -> bool {
  return host_get_local_time(out);
}

static auto host_sink_open(void* instance, int slot, int32_t kind) -> void* {
  (void)instance;
  if (slot < min_slot_with_rom || slot > max_slot_with_rom ||
      !sink_kind_is_known(kind)) {
    return nullptr;
  }
  const auto validated_kind = static_cast<PeripheralSinkKind>(kind);
  SinkRecord& record = sink_records.at(static_cast<size_t>(slot - 1));
  // The frontend names a destination by slot, so a slot streams one kind at a
  // time: a second kind would write into the first one's file.
  if (record.opened && record.kind != validated_kind) {
    return nullptr;
  }
  record.slot = slot;
  record.kind = validated_kind;
  return &record;
}

static auto host_sink_write(void* token, uint8_t byte) -> void {
  SinkRecord* record = sink_record(token);
  if (record == nullptr || !sink_attach(*record) ||
      byte_sink->write == nullptr) {
    return;
  }
  byte_sink->write(byte_sink_ctx, record->slot, byte);
}

static auto host_sink_ready(void* token) -> bool {
  SinkRecord* record = sink_record(token);
  if (record == nullptr || !sink_attach(*record) ||
      byte_sink->ready == nullptr) {
    return false;
  }
  return byte_sink->ready(byte_sink_ctx, record->slot);
}

static auto host_sink_close(void* token) -> void {
  SinkRecord* record = sink_record(token);
  if (record != nullptr) {
    sink_close_record(*record);
    // The next card in the slot states its own format and kind.
    record->line_sent = false;
    record->slot = 0;
    record->kind = peripheral_sink_none;
  }
}

static auto host_sink_read(void* token, uint8_t* byte) -> bool {
  SinkRecord* record = sink_record(token);
  if (record == nullptr || byte == nullptr || !sink_attach(*record) ||
      byte_sink->read == nullptr) {
    return false;
  }
  return byte_sink->read(byte_sink_ctx, record->slot, byte);
}

static auto host_sink_set_line(void* token, const PeripheralSerialLine* line)
    -> void {
  SinkRecord* record = sink_record(token);
  if (record == nullptr || line == nullptr) {
    return;
  }
  record->line = *line;
  record->line_sent = true;
  // Opening the slot replays the record, so the format is sent once.
  const bool was_open = record->opened;
  if (!sink_attach(*record) || !was_open || byte_sink->set_line == nullptr) {
    return;
  }
  byte_sink->set_line(byte_sink_ctx, record->slot, &record->line);
}

static auto host_sink_get_lines(void* token, uint8_t* lines) -> bool {
  SinkRecord* record = sink_record(token);
  if (record == nullptr || lines == nullptr || !sink_attach(*record) ||
      byte_sink->get_lines == nullptr) {
    return false;
  }
  return byte_sink->get_lines(byte_sink_ctx, record->slot, lines);
}

// Whatever the outgoing sink opened is its own to close; the records then
// reopen lazily under the incoming one, so a token minted before the swap
// keeps working and a guard restoring the previous sink hands it back clean.
auto linapple_set_byte_sink(const ByteSink* vtable, void* ctx)
    -> ByteSinkBinding {
  const ByteSinkBinding previous = {byte_sink, byte_sink_ctx};
  for (auto& record : sink_records) {
    sink_close_record(record);
  }
  byte_sink = vtable;
  byte_sink_ctx = ctx;
  return previous;
}

static auto sink_tick() -> void {
  if (byte_sink != nullptr && byte_sink->tick != nullptr) {
    byte_sink->tick(byte_sink_ctx);
  }
}

static HostInterface host_interface = {
    .Log = host_log,
    .AssertIrq = host_assert_irq,
    .RegisterIO = host_register_io,
    .RegisterCxROM = host_register_cx_rom,
    .RegisterExpansionROM = host_register_expansion_rom,
    .RegisterDirectIO = host_register_direct_io,
    .RegisterDirectIOStrobe = host_register_direct_io_strobe,
    .get_mem_ptr = host_get_mem_ptr,
    .GetCycles = host_get_cycles,
    .GetClockHz = host_get_clock_hz,
    .GetConfig = host_get_config,
    .SetConfig = host_set_config,
    .NotifyStatusChanged = host_notify_status_changed,
    .NotifyActivityChanged = host_notify_activity_changed,
    .AudioPushChannels = host_audio_push_channels,
    .ResetSystem = host_reset_system,
    .PrinterPutChar = nullptr,
    .PrinterGetStatus = nullptr,
    .SerialTransmitByte = nullptr,
    .SerialUpdateState = nullptr,
    .ReadFloatingBus = host_read_floating_bus,
    .GetLocalTime = host_get_local_time,
    .SinkOpen = host_sink_open,
    .SinkWrite = host_sink_write,
    .SinkReady = host_sink_ready,
    .SinkClose = host_sink_close,
    .SinkRead = host_sink_read,
    .SinkSetLine = host_sink_set_line,
    .SinkGetLines = host_sink_get_lines,
    .ScheduleEvent = host_schedule_event,
    .GetMachine = host_get_machine,
    .GetFrameCycles = host_get_frame_cycles,
};

// --- Command Queue ---

// Empty target_id broadcasts to entire slot.
constexpr size_t peripheral_target_id_size = linapple_peripheral_id_max;

namespace {
struct QueuedCommand {
  int slot = 0;
  uint32_t cmd_id = 0;
  size_t data_size = 0;
  char target_id[peripheral_target_id_size] = {};
  uint8_t data[PERIPHERAL_CMD_MAX_DATA] = {};
};
}  // namespace

static_assert(sizeof(static_cast<QueuedCommand*>(nullptr)->data) ==
                  PERIPHERAL_CMD_MAX_DATA,
              "QueuedCommand::data size must match PERIPHERAL_CMD_MAX_DATA");

// NOLINTNEXTLINE(bugprone-throwing-static-initialization) - std::queue default constructor does not throw under standard library
static std::queue<QueuedCommand> command_queue;
static std::mutex command_queue_mutex;

static auto peripheral_drain_command_queue() -> void {
  std::queue<QueuedCommand> local;
  {
    std::lock_guard<std::mutex> lock(command_queue_mutex);
    std::swap(local, command_queue);
  }
  while (!local.empty()) {
    const QueuedCommand& cmd = local.front();
    if (cmd.slot >= 0 && cmd.slot < static_cast<int>(num_slots)) {
      for (auto& ap : active_peripherals.at(static_cast<size_t>(cmd.slot))) {
        if (ap.api == nullptr || ap.api->command == nullptr) {
          continue;
        }
        if (cmd.target_id[0] != '\0' &&
            (ap.api->id == nullptr || strcmp(ap.api->id, cmd.target_id) != 0)) {
          continue;
        }
        ap.api->command(ap.instance, cmd.cmd_id, cmd.data, cmd.data_size);
      }
    }
    local.pop();
  }
}

static auto clear_all_peripherals() -> void {
  for (size_t i = 0; i < num_direct_handlers; ++i) {
    register_direct_io_handler(direct_io_handlers.at(i).addr, nullptr, nullptr,
                               nullptr);
  }
  num_direct_handlers = 0;
  direct_io_handlers.fill({});

  for (size_t i = 0; i < num_slots; ++i) {
    withdraw_audio_sources(i);
    peripheral_activity_state.at(i) = false;
    peripheral_activity_seen.at(i) = false;
    for (auto& ap : active_peripherals.at(i)) {
      if (ap.api != nullptr && ap.api->shutdown != nullptr) {
        ap.api->shutdown(ap.instance);
      }
    }
    active_peripherals.at(i).clear();
  }
  next_event_cycle = no_event;
  // A card that left its token open would otherwise hold the frontend's
  // destination past its own life.
  for (auto& record : sink_records) {
    sink_close_record(record);
    record.line_sent = false;
    record.slot = 0;
    record.kind = peripheral_sink_none;
  }
}

// --- Public Core API ---

auto peripheral_manager_init() -> void {
  {
    std::lock_guard<std::mutex> lock(command_queue_mutex);
    command_queue = {};
  }
  clear_all_peripherals();
}

auto peripheral_manager_reset() -> void {
  // Before the cards' reset entries, so a reset that schedules keeps its
  // event.
  clear_all_events();
  peripheral_activity_state.fill(false);
  peripheral_activity_seen.fill(false);
  for (size_t i = 0; i < num_slots; ++i) {
    for (auto& ap : active_peripherals.at(i)) {
      if (ap.api != nullptr && ap.api->reset != nullptr) {
        ap.api->reset(ap.instance);
      }
    }
  }
}

auto peripheral_manager_shutdown() -> void {
  clear_all_peripherals();
  memset(peripheral_activity_state.data(), 0,
         sizeof(peripheral_activity_state));
  peripheral_activity_seen.fill(false);

  {
    const std::lock_guard<std::mutex> lock(command_queue_mutex);
    while (!command_queue.empty()) {
      command_queue.pop();
    }
  }
  num_direct_handlers = 0;
}

auto peripheral_manager_think(uint32_t cycles) -> void {
  peripheral_drain_command_queue();
  // A sink that fell over gets its retry in before the cards poll it, so a
  // card waiting on it is released in the same batch the sink recovers.
  sink_tick();
  for (size_t i = 0; i < num_slots; ++i) {
    for (const auto& ap : active_peripherals.at(i)) {
      if (ap.api != nullptr && ap.api->think != nullptr) {
        ap.api->think(ap.instance, cycles);
      }
    }
  }
}

auto peripheral_manager_on_vblank(bool vblank) -> void {
  for (size_t i = 0; i < num_slots; ++i) {
    for (const auto& ap : active_peripherals.at(i)) {
      if (ap.api != nullptr && ap.api->on_vblank != nullptr) {
        ap.api->on_vblank(ap.instance, vblank);
      }
    }
  }
}

auto peripheral_is_any_active() -> bool {
  for (size_t i = 0; i < num_slots; ++i) {
    if (peripheral_activity_state.at(i)) {
      return true;
    }
  }
  return false;
}

auto peripheral_register(Peripheral* api, int slot) -> int {
  if (api == nullptr || slot < 0 || slot >= static_cast<int>(num_slots)) {
    return -1;
  }
  if (api->abi_version != LINAPPLE_ABI_VERSION) {
    return -1;
  }

  if ((api->compatible_slots & (1U << static_cast<uint32_t>(slot))) == 0U) {
    return -1;
  }

  if (slot != 0 && !active_peripherals.at(static_cast<size_t>(slot)).empty()) {
    Logger::warning(
        "Slot %d already has a peripheral registered. Overwriting is not "
        "permitted.\n",
        slot);
    return -1;
  }

  ActivePeripheral ap{};
  ap.api = api;
  ap.slot = slot;
  active_peripherals.at(static_cast<size_t>(slot)).push_back(ap);

  void* instance = api->init(slot, &host_interface);
  if (instance == nullptr) {
    active_peripherals.at(static_cast<size_t>(slot)).pop_back();
    return -1;
  }

  active_peripherals.at(static_cast<size_t>(slot)).back().instance = instance;

  announce_audio_source(slot, api, instance);

  return 0;
}

static auto remove_direct_io_handlers_for_instance(const void* instance)
    -> void {
  if (instance == nullptr) {
    return;
  }

  size_t j = 0;
  for (size_t i = 0; i < num_direct_handlers; ++i) {
    if (direct_io_handlers.at(i).instance == instance) {
      register_direct_io_handler(direct_io_handlers.at(i).addr, nullptr,
                                 nullptr, nullptr);
    } else {
      if (i != j) {
        direct_io_handlers.at(j) = direct_io_handlers.at(i);
      }
      j++;
    }
  }

  for (size_t i = j; i < num_direct_handlers; ++i) {
    direct_io_handlers.at(i) = {};
  }
  num_direct_handlers = j;
}

auto peripheral_unregister(int slot) -> int {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return -1;
  }
  withdraw_audio_sources(static_cast<size_t>(slot));
  auto& slot_peripherals = active_peripherals.at(static_cast<size_t>(slot));
  for (const auto& ap : slot_peripherals) {
    remove_direct_io_handlers_for_instance(ap.instance);
    if (ap.api != nullptr && ap.api->shutdown != nullptr) {
      ap.api->shutdown(ap.instance);
    }
  }
  slot_peripherals.clear();
  recompute_next_event_cycle();
  register_io_handler(static_cast<uint32_t>(slot), nullptr, nullptr, nullptr,
                      nullptr, nullptr, nullptr);
  // The page a card registered stays in the store and the live image otherwise,
  // so a slot scan would still find the departed card's identification bytes.
  uint8_t* cxrom = mem_get_cx_rom_peripheral();
  if (slot >= min_slot_with_rom && slot <= max_slot_with_rom &&
      cxrom != nullptr) {
    memset(cxrom + (static_cast<uint16_t>(slot) << addr_slot_rom_shift), 0,
           cxrom_slot_size);
    mem_refresh_cx_page(slot);
  }
  return 0;
}

auto peripheral_command(int slot, uint32_t cmd_id, const void* data,
                        size_t size) -> PeripheralStatus {
  if (slot < 0 || slot >= static_cast<int>(num_slots) ||
      size > PERIPHERAL_CMD_MAX_DATA || (size > 0 && data == nullptr)) {
    return peripheral_error;
  }
  QueuedCommand cmd{};
  cmd.slot = slot;
  cmd.cmd_id = cmd_id;
  cmd.data_size = size;
  if (size > 0) {
    memcpy(cmd.data, data, size);
  }
  const std::lock_guard<std::mutex> lock(command_queue_mutex);
  command_queue.push(cmd);
  return peripheral_ok;
}

// Lookup peripheral by descriptor ID.
static auto peripheral_by_id(int slot, const char* peripheral_id)
    -> ActivePeripheral* {
  if (slot < 0 || slot >= static_cast<int>(num_slots) ||
      peripheral_id == nullptr) {
    return nullptr;
  }
  for (auto& ap : active_peripherals.at(static_cast<size_t>(slot))) {
    if (ap.api != nullptr && ap.api->id != nullptr &&
        strcmp(ap.api->id, peripheral_id) == 0) {
      return &ap;
    }
  }
  return nullptr;
}

auto peripheral_present(int slot, const char* peripheral_id) -> bool {
  return peripheral_by_id(slot, peripheral_id) != nullptr;
}

auto peripheral_slot_of(const char* peripheral_id) -> int {
  if (peripheral_id == nullptr) {
    return -1;
  }
  for (int slot = 0; slot < static_cast<int>(num_slots); ++slot) {
    if (peripheral_by_id(slot, peripheral_id) != nullptr) {
      return slot;
    }
  }
  return -1;
}

auto peripheral_activity_poll(int slot) -> bool {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return false;
  }
  bool& seen = peripheral_activity_seen.at(static_cast<size_t>(slot));
  const bool was_seen = seen;
  seen = false;
  return was_seen;
}

auto linapple_peripheral_active_count() -> size_t {
  size_t total = 0;
  for (const auto& slot_list : active_peripherals) {
    total += slot_list.size();
  }
  return total;
}

auto linapple_peripheral_get_active(size_t index, LinappleSlotDeviceInfo* out)
    -> LinappleStatus {
  if (out == nullptr) {
    return linapple_err_invalid_argument;
  }
  size_t cursor = 0;
  for (size_t slot = 0; slot < active_peripherals.size(); ++slot) {
    for (const auto& ap : active_peripherals.at(slot)) {
      if (cursor == index) {
        memset(out, 0, sizeof(*out));
        out->slot = static_cast<int32_t>(slot);
        if (ap.api != nullptr && ap.api->id != nullptr) {
          util_safe_strcpy(out->id, ap.api->id, sizeof(out->id));
        }
        if (ap.api != nullptr && ap.api->name != nullptr) {
          util_safe_strcpy(out->name, ap.api->name, sizeof(out->name));
        }
        return linapple_ok;
      }
      ++cursor;
    }
  }
  return linapple_err_not_found;
}

auto linapple_peripheral_slot_of(const char* peripheral_id) -> int {
  return peripheral_slot_of(peripheral_id);
}

auto linapple_peripheral_present(int slot, const char* peripheral_id) -> bool {
  return peripheral_present(slot, peripheral_id);
}

auto linapple_peripheral_get_slot_id(int slot, LinappleStringBuf out,
                                     size_t* out_required) -> LinappleStatus {
  core::SlotNumber parsed{};
  if (!core::SlotNumber::parse_expansion(slot, &parsed)) {
    return linapple_err_invalid_argument;
  }
  core::BoundedOutBuf out_buf{};
  if (!core::BoundedOutBuf::from_c(out, &out_buf)) {
    return linapple_err_invalid_argument;
  }
  const auto& slot_list =
      active_peripherals.at(static_cast<size_t>(parsed.value));
  if (slot_list.empty() || slot_list.front().api == nullptr ||
      slot_list.front().api->id == nullptr) {
    return linapple_err_not_found;
  }
  return out_buf.write(slot_list.front().api->id, out_required);
}

auto linapple_peripheral_poll_activity(int slot) -> bool {
  return peripheral_activity_poll(slot);
}

auto linapple_peripheral_reset_all() -> void { peripheral_manager_reset(); }

// A card may act on a command only in its think, so a zero-cycle think is
// what makes the command's effect visible.
auto linapple_peripheral_flush_commands() -> void {
  peripheral_manager_think(0);
}

auto linapple_peripheral_command(int slot, uint32_t cmd_id, const void* data,
                                 size_t size) -> PeripheralStatus {
  if (slot < 0 || slot >= num_slots || size > PERIPHERAL_CMD_MAX_DATA ||
      (size > 0 && data == nullptr)) {
    return peripheral_error;
  }
  return peripheral_command(slot, cmd_id, data, size);
}

auto linapple_peripheral_query(int slot, uint32_t cmd_id, void* out,
                               size_t* out_size) -> PeripheralStatus {
  if (slot < 0 || slot >= num_slots || out_size == nullptr) {
    return peripheral_error;
  }
  return peripheral_query(slot, cmd_id, out, out_size);
}

auto linapple_peripheral_command_by_id(int slot, const char* peripheral_id,
                                       uint32_t cmd_id, const void* data,
                                       size_t size) -> PeripheralStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      size > PERIPHERAL_CMD_MAX_DATA || (size > 0 && data == nullptr)) {
    return peripheral_error;
  }
  return peripheral_command_by_id(slot, peripheral_id, cmd_id, data, size);
}

auto linapple_peripheral_query_by_id(int slot, const char* peripheral_id,
                                     uint32_t cmd_id, void* out,
                                     size_t* out_size) -> PeripheralStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out_size == nullptr) {
    return peripheral_error;
  }
  return peripheral_query_by_id(slot, peripheral_id, cmd_id, out, out_size);
}

auto linapple_peripheral_command_sync(int slot, const char* peripheral_id,
                                      uint32_t cmd_id, const void* data,
                                      size_t size, int32_t* out_result)
    -> LinappleStatus {
  if (peripheral_id == nullptr || out_result == nullptr ||
      size > PERIPHERAL_CMD_MAX_DATA || (size > 0 && data == nullptr)) {
    return linapple_err_invalid_argument;
  }
  // Commands queued earlier land first, so this one sees the state they made.
  peripheral_drain_command_queue();
  const ActivePeripheral* ap = peripheral_by_id(slot, peripheral_id);
  if (ap == nullptr || ap->api->command == nullptr) {
    return linapple_err_not_found;
  }
  *out_result =
      static_cast<int32_t>(ap->api->command(ap->instance, cmd_id, data, size));
  return linapple_ok;
}

auto peripheral_command_by_id(int slot, const char* peripheral_id,
                              uint32_t cmd_id, const void* data, size_t size)
    -> PeripheralStatus {
  if (slot < 0 || slot >= static_cast<int>(num_slots) ||
      size > PERIPHERAL_CMD_MAX_DATA || peripheral_id == nullptr ||
      (size > 0 && data == nullptr)) {
    return peripheral_error;
  }
  if (strlen(peripheral_id) >= peripheral_target_id_size) {
    return peripheral_error;
  }
  if (peripheral_by_id(slot, peripheral_id) == nullptr) {
    return peripheral_error;
  }

  QueuedCommand cmd{};
  cmd.slot = slot;
  cmd.cmd_id = cmd_id;
  cmd.data_size = size;
  util_safe_strcpy(cmd.target_id, peripheral_id, peripheral_target_id_size);
  if (size > 0) {
    memcpy(cmd.data, data, size);
  }
  const std::lock_guard<std::mutex> lock(command_queue_mutex);
  command_queue.push(cmd);
  return peripheral_ok;
}

auto peripheral_query_by_id(int slot, const char* peripheral_id,
                            uint32_t cmd_id, void* out, size_t* out_size)
    -> PeripheralStatus {
  if (out_size == nullptr) {
    return peripheral_error;
  }
  const ActivePeripheral* ap = peripheral_by_id(slot, peripheral_id);
  if (ap == nullptr || ap->api->query == nullptr) {
    return peripheral_error;
  }
  return ap->api->query(ap->instance, cmd_id, out, out_size);
}

auto peripheral_query(int slot, uint32_t cmd_id, void* out, size_t* out_size)
    -> PeripheralStatus {
  if (slot < 0 || slot >= static_cast<int>(num_slots) || out_size == nullptr) {
    return peripheral_error;
  }
  const auto& slot_peripherals =
      active_peripherals.at(static_cast<size_t>(slot));
  if (slot_peripherals.empty()) {
    return peripheral_error;
  }

  for (const auto& ap : slot_peripherals) {
    if (ap.api != nullptr && ap.api->query != nullptr) {
      const PeripheralStatus status =
          ap.api->query(ap.instance, cmd_id, out, out_size);
      if (status != peripheral_incompatible) {
        return status;
      }
    }
  }
  return peripheral_error;
}

auto peripheral_get_manifest(void* manifest_ptr) -> void {
  if (manifest_ptr == nullptr) {
    return;
  }
  auto* manifest = static_cast<SS_PERIPHERAL_MANIFEST*>(manifest_ptr);
  memset(manifest, 0, sizeof(SS_PERIPHERAL_MANIFEST));
  manifest->unit_hdr.length = sizeof(SS_PERIPHERAL_MANIFEST);
  for (size_t i = 0; i < num_slots; ++i) {
    const auto& slot_peripherals = active_peripherals.at(i);
    if (!slot_peripherals.empty() && slot_peripherals.front().api != nullptr) {
      util_safe_strcpy(manifest->peripherals[i].name,
                       slot_peripherals.front().api->name, max_peripheral_name);
      manifest->peripherals[i].version =
          static_cast<uint32_t>(slot_peripherals.front().api->abi_version);
    }
  }
}

auto peripheral_verify_manifest(const void* manifest_ptr) -> bool {
  if (manifest_ptr == nullptr) {
    return false;
  }
  const auto* manifest =
      static_cast<const SS_PERIPHERAL_MANIFEST*>(manifest_ptr);
  for (size_t i = 0; i < num_slots; ++i) {
    const auto& slot_peripherals = active_peripherals.at(i);
    const SS_PERIPHERAL_INFO& pi = manifest->peripherals[i];
    if (pi.name[0] == '\0') {
      if (!slot_peripherals.empty()) {
        return false;
      }
      continue;
    }
    // Match slot 0 devices by descriptor name regardless of load order.
    bool named_device_present = false;
    for (const auto& ap : slot_peripherals) {
      if (ap.api != nullptr && strcmp(ap.api->name, pi.name) == 0) {
        named_device_present = true;
        break;
      }
    }
    if (!named_device_present) {
      return false;
    }
  }
  return true;
}

auto peripheral_save_state(int slot, void* buffer, size_t* size) -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots)) {
    return;
  }
  const auto& slot_peripherals =
      active_peripherals.at(static_cast<size_t>(slot));
  if (slot_peripherals.empty()) {
    if (size != nullptr) {
      *size = 0;
    }
    return;
  }
  const auto& ap = slot_peripherals.front();
  if (ap.api != nullptr && ap.api->save_state != nullptr) {
    ap.api->save_state(ap.instance, buffer, size);
  } else if (size != nullptr) {
    *size = 0;
  }
}

auto peripheral_load_state(int slot, const void* buffer, size_t size)
    -> PeripheralStatus {
  if (slot < 0 || slot >= static_cast<int>(num_slots) || buffer == nullptr) {
    return peripheral_error;
  }
  const auto& slot_peripherals =
      active_peripherals.at(static_cast<size_t>(slot));
  if (slot_peripherals.empty()) {
    return peripheral_incompatible;
  }

  const auto& ap = slot_peripherals.front();
  if (ap.api == nullptr || ap.api->load_state == nullptr) {
    return peripheral_incompatible;
  }
  return ap.api->load_state(ap.instance, buffer, size);
}

auto peripheral_save_state_by_name(int slot, const char* name, void* buffer,
                                   size_t* size) -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots) || name == nullptr) {
    return;
  }
  const auto& slot_peripherals =
      active_peripherals.at(static_cast<size_t>(slot));
  for (const auto& ap : slot_peripherals) {
    if (ap.api != nullptr && strcmp(ap.api->name, name) == 0) {
      if (ap.api->save_state != nullptr) {
        ap.api->save_state(ap.instance, buffer, size);
      }
      return;
    }
  }
  if (size != nullptr) {
    *size = 0;
  }
}

auto peripheral_load_state_by_name(int slot, const char* name,
                                   const void* buffer, size_t size) -> void {
  if (slot < 0 || slot >= static_cast<int>(num_slots) || name == nullptr ||
      buffer == nullptr) {
    return;
  }
  const auto& slot_peripherals =
      active_peripherals.at(static_cast<size_t>(slot));
  for (const auto& ap : slot_peripherals) {
    if (ap.api != nullptr && strcmp(ap.api->name, name) == 0) {
      if (ap.api->load_state != nullptr) {
        ap.api->load_state(ap.instance, buffer, size);
      }
      return;
    }
  }
}

// NOLINTEND(misc-include-cleaner)
