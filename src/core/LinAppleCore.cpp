// SPDX-License-Identifier: GPL-2.0-only
#include "linapple/LinAppleCore.h"

#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Debugger/Debug.h"
#include "Peripheral.h"
#include "Peripheral_Audio.h"
#include "Peripheral_Controls.h"
#include "Peripheral_Storage.h"
#include "Peripheral_Types.h"
#include "apple2/Apple2Types.h"
#include "apple2/CPU.h"
#include "apple2/Memory.h"
#include "apple2/Snapshot.h"
#include "apple2/SnapshotTypes.h"
#include "apple2/SwitchInputs.h"
#include "apple2/Video.h"
#include "apple2/peripherals/Peripheral_Internal.h"
#include "apple2/peripherals/disk/DiskCommands.h"
#include "apple2/peripherals/harddisk/HarddiskCommands.h"
#include "apple2/peripherals/joystick/JoystickCommands.h"
#include "apple2/peripherals/keyboard/KeyboardCommands.h"
#include "apple2/peripherals/mouse/MouseCommands.h"
#include "apple2/peripherals/super_serial_card/SuperSerialCommands.h"
#include "core/Asset.h"
#include "core/BasicLiveSync.h"
#include "core/CoreState.h"
#include "core/DomainPrimitives.h"
#include "core/Log.h"
#include "core/ProgramLoader.h"
#include "core/Registry.h"
#include "util/Util_Path.h"
#include "util/Util_Text.h"

using Logger::error;

const char* app_title = title_apple_2e_enhanced;

Apple2Type current_apple2_type = A2TYPE_APPLE2EENHANCED;
Apple2Language current_language = A2LANG_US;

uint32_t emul_msec = 0;
bool full_speed = false;

constexpr int bytes_per_pixel = 4;
constexpr double speed_subnormal_base = 0.5;
constexpr double speed_subnormal_scale = 0.05;
constexpr double speed_normal_divisor = 10.0;

SystemState system_state;

double current_clk_6502 = clock_6502;

namespace {

constexpr uint64_t cpu_test_max_cycles = 100000000;
constexpr int full_speed_disk_iterations = 100;

// Held across every call into the frontend, so a register or clear returns
// only once no callback of the old descriptor is running and none can start.
// Recursive because a callback may register, and registering audio replays
// the current sources through the new descriptor.
std::recursive_mutex frontend_callbacks_mutex;
LinappleFrontendCallbacks frontend_callbacks{};
// Lets the per-push and per-frame paths skip the lock when nobody listens.
std::atomic<uint32_t> frontend_capabilities{linapple_frontend_cap_none};
bool frontend_log_forwarding = false;
// video_draw_mutex is recursive, so the holder is tracked here to refuse a
// nested acquire and a release from a thread that holds nothing.
std::atomic<std::thread::id> video_frame_holder{};

// Every struct_size a released header has produced. The descriptor is
// append-only, so each ends where a newer one adds a member.
constexpr std::array<size_t, 8> frontend_descriptor_sizes = {
    offsetof(LinappleFrontendCallbacks, on_video_frame),
    offsetof(LinappleFrontendCallbacks, on_audio_channels),
    offsetof(LinappleFrontendCallbacks, on_audio_source_register),
    offsetof(LinappleFrontendCallbacks, on_audio_source_unregister),
    offsetof(LinappleFrontendCallbacks, on_title_changed),
    offsetof(LinappleFrontendCallbacks, on_log),
    offsetof(LinappleFrontendCallbacks, on_status_refresh),
    sizeof(LinappleFrontendCallbacks),
};

auto frontend_listens(uint32_t capability) -> bool {
  return (frontend_capabilities.load(std::memory_order_acquire) & capability) !=
         0U;
}

auto frontend_has(uint32_t capability) -> bool {
  return (frontend_callbacks.capabilities & capability) != 0U;
}

auto to_abi_log_level(LogLevel level) -> int32_t {
  switch (level) {
    case LogLevel::error:
      return linapple_log_error;
    case LogLevel::warning:
      return linapple_log_warning;
    case LogLevel::info:
      return linapple_log_info;
    case LogLevel::perf:
      return linapple_log_perf;
    default:
      return linapple_log_debug;
  }
}

auto forward_log(LogLevel level, const char* message) -> void {
  if (!frontend_listens(linapple_frontend_cap_log)) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_log)) {
    frontend_callbacks.on_log(frontend_callbacks.ctx, to_abi_log_level(level),
                              message);
  }
}

auto validate_frontend_callbacks(const LinappleFrontendCallbacks& callbacks)
    -> LinappleStatus {
  constexpr uint32_t known_caps =
      linapple_frontend_cap_video | linapple_frontend_cap_audio |
      linapple_frontend_cap_title | linapple_frontend_cap_log |
      linapple_frontend_cap_status;
  if ((callbacks.capabilities & ~known_caps) != 0U) {
    return linapple_err_invalid_argument;
  }
  const bool has_video =
      (callbacks.capabilities & linapple_frontend_cap_video) != 0U;
  if (has_video != (callbacks.on_video_frame != nullptr)) {
    return linapple_err_invalid_argument;
  }
  const bool has_audio =
      (callbacks.capabilities & linapple_frontend_cap_audio) != 0U;
  const bool any_audio_cb = callbacks.on_audio_channels != nullptr ||
                            callbacks.on_audio_source_register != nullptr ||
                            callbacks.on_audio_source_unregister != nullptr;
  const bool all_audio_cb = callbacks.on_audio_channels != nullptr &&
                            callbacks.on_audio_source_register != nullptr &&
                            callbacks.on_audio_source_unregister != nullptr;
  if (has_audio ? !all_audio_cb : any_audio_cb) {
    return linapple_err_invalid_argument;
  }
  const bool has_title =
      (callbacks.capabilities & linapple_frontend_cap_title) != 0U;
  if (has_title != (callbacks.on_title_changed != nullptr)) {
    return linapple_err_invalid_argument;
  }
  const bool has_log =
      (callbacks.capabilities & linapple_frontend_cap_log) != 0U;
  if (has_log != (callbacks.on_log != nullptr)) {
    return linapple_err_invalid_argument;
  }
  const bool has_status =
      (callbacks.capabilities & linapple_frontend_cap_status) != 0U;
  if (has_status != (callbacks.on_status_refresh != nullptr)) {
    return linapple_err_invalid_argument;
  }
  return linapple_ok;
}

// The ABI enums restate internal enums by value so the public headers need no
// apple2/ include. A renumbered internal value fails the build here.
constexpr auto mirrors(int abi_value, int internal_value) -> bool {
  return abi_value == internal_value;
}
static_assert(
    mirrors(linapple_machine_apple2, A2TYPE_APPLE2) &&
        mirrors(linapple_machine_apple2_plus, A2TYPE_APPLE2PLUS) &&
        mirrors(linapple_machine_apple2_jplus, A2TYPE_APPLE2JPLUS) &&
        mirrors(linapple_machine_clone_pravets82, A2TYPE_CLONE_PRAVETS82) &&
        mirrors(linapple_machine_clone_pravets8m, A2TYPE_CLONE_PRAVETS8M) &&
        mirrors(linapple_machine_clone_base64a, A2TYPE_CLONE_BASE64A) &&
        mirrors(linapple_machine_apple2e, A2TYPE_APPLE2E) &&
        mirrors(linapple_machine_apple2e_enhanced, A2TYPE_APPLE2EENHANCED) &&
        mirrors(linapple_machine_clone_pravets8c, A2TYPE_CLONE_PRAVETS8C) &&
        mirrors(linapple_machine_clone_tk3000e, A2TYPE_CLONE_TK3000E),
    "LinappleMachineType must mirror Apple2Type");
static_assert(mirrors(linapple_lang_us, A2LANG_US) &&
                  mirrors(linapple_lang_uk, A2LANG_UK) &&
                  mirrors(linapple_lang_fr, A2LANG_FR) &&
                  mirrors(linapple_lang_de, A2LANG_DE) &&
                  mirrors(linapple_lang_jp_roman, A2LANG_JP_ROMAN) &&
                  mirrors(linapple_lang_jp_kana, A2LANG_JP_KANA),
              "LinappleLanguage must mirror Apple2Language");
static_assert(
    mirrors(linapple_program_ok, static_cast<int>(program_load_ok)) &&
        mirrors(linapple_program_not_a_program,
                static_cast<int>(program_load_not_a_program)) &&
        mirrors(linapple_program_file_error,
                static_cast<int>(program_load_file_error)) &&
        mirrors(linapple_program_invalid,
                static_cast<int>(program_load_invalid)),
    "LinappleProgramLoadResult must mirror ProgramLoadResult");
static_assert(
    mirrors(linapple_basic_line_explicit, basic_line_mode_explicit) &&
        mirrors(linapple_basic_line_positional, basic_line_mode_positional),
    "LinappleBasicLineMode must mirror BasicLineMode");
static_assert(
    mirrors(linapple_log_silent, static_cast<int>(LogLevel::silent)) &&
        mirrors(linapple_log_error, static_cast<int>(LogLevel::error)) &&
        mirrors(linapple_log_warning, static_cast<int>(LogLevel::warning)) &&
        mirrors(linapple_log_info, static_cast<int>(LogLevel::info)) &&
        mirrors(linapple_log_perf, static_cast<int>(LogLevel::perf)) &&
        mirrors(linapple_log_debug, static_cast<int>(LogLevel::debug)),
    "LinappleLogLevel must mirror LogLevel");
static_assert(mirrors(linapple_video_mono_custom, VT_MONO_CUSTOM) &&
                  mirrors(linapple_video_color_standard, VT_COLOR_STANDARD) &&
                  mirrors(linapple_video_color_text_optimized,
                          VT_COLOR_TEXT_OPTIMIZED) &&
                  mirrors(linapple_video_color_tvemu, VT_COLOR_TVEMU) &&
                  mirrors(linapple_video_color_half_shift_dim,
                          VT_COLOR_HALF_SHIFT_DIM) &&
                  mirrors(linapple_video_mono_amber, VT_MONO_AMBER) &&
                  mirrors(linapple_video_mono_green, VT_MONO_GREEN) &&
                  mirrors(linapple_video_mono_white, VT_MONO_WHITE) &&
                  mirrors(linapple_video_num_modes, VT_NUM_MODES),
              "LinappleVideoMode must mirror VideoType");

auto is_valid_machine_type(int32_t type) noexcept -> bool {
  switch (type) {
    case linapple_machine_apple2:
    case linapple_machine_apple2_plus:
    case linapple_machine_apple2_jplus:
    case linapple_machine_clone_pravets82:
    case linapple_machine_clone_pravets8m:
    case linapple_machine_clone_base64a:
    case linapple_machine_apple2e:
    case linapple_machine_apple2e_enhanced:
    case linapple_machine_clone_pravets8c:
    case linapple_machine_clone_tk3000e:
      return true;
    default:
      return false;
  }
}

auto is_valid_language(int32_t lang) noexcept -> bool {
  switch (lang) {
    case linapple_lang_us:
    case linapple_lang_uk:
    case linapple_lang_fr:
    case linapple_lang_de:
    case linapple_lang_jp_roman:
    case linapple_lang_jp_kana:
      return true;
    default:
      return false;
  }
}

uint32_t turbo_start_ms = 0;
bool was_turbo = false;
bool user_turbo = false;
bool disk_turbo_enabled = true;

auto any_key_held() -> bool {
  uint8_t held = 0;
  size_t size = sizeof(held);
  if (peripheral_query_by_id(0, "linapple.keyboard",
                             keyboard_query_any_key_down, &held,
                             &size) != peripheral_ok) {
    return false;
  }
  return held != 0;
}

// Pause disk turbo while a key is held so bursts don't trip //e auto-repeat.
auto is_disk_turbo() -> bool {
  return disk_turbo_enabled && peripheral_is_any_active() && !any_key_held();
}

auto is_user_turbo() -> bool {
  return user_turbo || (system_state.speed >= emulation_speed_max);
}

auto should_run_full_speed() -> bool {
  const bool disk_turbo = is_disk_turbo();
  const bool user_turbo_active = is_user_turbo();
  const bool should_turbo = disk_turbo || user_turbo_active;

  if (should_turbo && !was_turbo) {
    turbo_start_ms = linapple_get_ticks();
    Logger::perf("Full-speed mode engaged (disk=%d, user=%d)\n",
                 disk_turbo ? 1 : 0, user_turbo_active ? 1 : 0);
  } else if (!should_turbo && was_turbo) {
    const uint32_t elapsed = linapple_get_ticks() - turbo_start_ms;
    Logger::perf("Full-speed mode disengaged after %ums\n", elapsed);
  }

  was_turbo = should_turbo;
  full_speed = should_turbo;
  return should_turbo;
}

auto extension_matches_list(const char* ext, const char* list) -> bool {
  if (ext == nullptr || list == nullptr || *list == '\0') {
    return false;
  }
  if (*ext == '.') {
    ++ext;
  }
  const size_t ext_len = std::strlen(ext);
  if (ext_len == 0) {
    return false;
  }
  const char* p = list;
  while (*p != '\0') {
    while (*p == ';' || *p == ' ' || *p == ',') {
      ++p;
    }
    if (*p == '\0') {
      break;
    }
    const char* start = p;
    while (*p != '\0' && *p != ';' && *p != ' ' && *p != ',') {
      ++p;
    }
    const size_t len = static_cast<size_t>(p - start);
    if (len == ext_len && strncasecmp(ext, start, len) == 0) {
      return true;
    }
  }
  return false;
}

}  // namespace

auto frontend_forward_audio_channels(const char* peripheral_id, int slot,
                                     const float* const* channels,
                                     size_t num_channels, size_t num_samples)
    -> void {
  if (!frontend_listens(linapple_frontend_cap_audio)) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_audio)) {
    frontend_callbacks.on_audio_channels(frontend_callbacks.ctx, peripheral_id,
                                         slot, channels, num_channels,
                                         num_samples);
  }
}

auto frontend_forward_audio_source_register(int slot, const char* peripheral_id,
                                            const PeripheralAudioInfo* info)
    -> void {
  if (info == nullptr || !frontend_listens(linapple_frontend_cap_audio)) {
    return;
  }
  LinappleAudioInfo abi_info{};
  abi_info.time_base = info->time_base;
  abi_info.cycle_divisor = info->cycle_divisor;
  abi_info.sample_rate = info->sample_rate;
  abi_info.num_channels =
      std::min<uint32_t>(info->num_channels, linapple_audio_max_channels);
  abi_info.peak_magnitude = info->peak_magnitude;
  for (uint32_t i = 0; i < abi_info.num_channels; ++i) {
    util_safe_strcpy(abi_info.channels[i].name, info->channels[i].name,
                     sizeof(abi_info.channels[i].name));
    abi_info.channels[i].default_pan_left = info->channels[i].default_pan_left;
    abi_info.channels[i].default_pan_right =
        info->channels[i].default_pan_right;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_audio)) {
    frontend_callbacks.on_audio_source_register(frontend_callbacks.ctx, slot,
                                                peripheral_id, &abi_info);
  }
}

auto frontend_forward_audio_source_unregister(int slot,
                                              const char* peripheral_id)
    -> void {
  if (!frontend_listens(linapple_frontend_cap_audio)) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_audio)) {
    frontend_callbacks.on_audio_source_unregister(frontend_callbacks.ctx, slot,
                                                  peripheral_id);
  }
}

auto linapple_update_title(const char* title) -> void {
  if (title == nullptr || !frontend_listens(linapple_frontend_cap_title)) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_title)) {
    frontend_callbacks.on_title_changed(frontend_callbacks.ctx, title);
  }
}

auto linapple_get_ticks() -> uint32_t {
  static auto start_time = std::chrono::steady_clock::now();
  auto now = std::chrono::steady_clock::now();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time)
      .count();
}

auto linapple_init() -> int {
  uint32_t disk_turbo = 1;
  config_load_int("Configuration", "Disk Turbo", &disk_turbo);
  disk_turbo_enabled = (disk_turbo != 0);

  mem_pre_initialize();
  if (!asset_init()) {
    linapple_shutdown();
    return -1;
  }
  video_create_color_mix_map();

  if (mem_initialize() != 0) {
    linapple_shutdown();
    return -1;
  }
  cpu_initialize();
  video_initialize();

  peripheral_manager_init();
  peripheral_register_internal();

  // The resting levels depend on the model and on whether a keyboard hangs on
  // the connector, which the bridge knows and no card does; a //e with none
  // reads PB0 and PB1 high and self-tests at reset (IIe Technical Note #9).
  const bool keyboard_present = peripheral_present(0, "linapple.keyboard");
  switch_inputs_reset_configuration(!is_apple2(), keyboard_present);
  if (!is_apple2() && !keyboard_present) {
    Logger::warning(
        "no keyboard card: the //e runs with its keyboard unplugged and "
        "self-tests unless a game controller is configured\n");
  }
  return 0;
}

auto linapple_register_peripherals() -> void { peripheral_register_internal(); }

auto linapple_request_card_for_run(const char* id) -> void {
  peripheral_request_card_for_run(id);
}

auto linapple_requested_slot() -> int { return peripheral_requested_slot(); }

auto linapple_shutdown() -> void {
  basic_sync_shutdown();
  peripheral_manager_shutdown();
  peripheral_plugins_shutdown();
  video_destroy();
  mem_destroy();
  asset_quit();
}

auto linapple_reset_hard() -> void {
  mem_reset();
  video_reset_state();
  cpu_reset();
  peripheral_manager_reset();
}

auto linapple_reset_soft() -> void {
  // The //e MMU has no RESET' pin. It recognises the 6502's reset fingerprint,
  // three page-1 accesses then $FFFC, and turns every soft switch off as that
  // fetch begins, so the vector always comes out of ROM even with high RAM
  // read-enabled (Sather, Understanding the Apple IIe, 4-14 to 4-15 and
  // 5-23). The 16K RAM card has no such hook: RESET' at its slot changes
  // nothing, and a II Plus fetches the vector from whatever is read-enabled
  // (Sather, Understanding the Apple II, 5-28 and 5-30).
  if (!is_apple2()) {
    mem_reset_paging();
  }
  cpu_reset();
}

auto linapple_cpu_test(const char* test_file, uint16_t trap_addr) -> void {
  if (test_file == nullptr) {
    return;
  }
  if (trap_addr == 0) {
    trap_addr = TRAP_NMOS_DEFAULT;
  }
  if (linapple_init() != 0) {
    error("Failed to initialize core for CPU test\n");
    return;
  }
  if (linapple_load_program(test_file) != 0) {
    error("Failed to load test file: %s\n", test_file);
    return;
  }
  cpu_get_registers()->pc = 0x0400;  // NMOS 6502 functional test entry
  uint64_t count = 0;
  while (count < cpu_test_max_cycles) {
    uint32_t executed = cpu_execute(1);
    if (executed == 0) {
      break;
    }
    cpu_add_cumulative_cycles(executed);
    count += executed;
    if (cpu_get_registers()->pc == trap_addr) {
      printf("CPU trapped at 0x%04X after %" PRIu64 " cycles\n",
             cpu_get_registers()->pc, count);
      break;
    }
  }
  if (cpu_get_registers()->pc != trap_addr) {
    printf("CPU DID NOT TRAP. final pc=0x%04X after %" PRIu64 " cycles\n",
           cpu_get_registers()->pc, count);
  }
  linapple_shutdown();
}

// Sized with a NULL probe first, so no list is cut to a fixed buffer.
template <typename Query>
static auto read_extension_list(Query query, std::string* out) -> bool {
  size_t size = 0;
  if (query(nullptr, &size) != peripheral_ok || size == 0) {
    return false;
  }
  std::vector<char> list(size, '\0');
  if (query(list.data(), &size) != peripheral_ok) {
    return false;
  }
  list.back() = '\0';
  out->assign(list.data());
  return true;
}

auto linapple_get_supported_disk_extensions(int slot, LinappleStringBuf out,
                                            size_t* out_required)
    -> LinappleStatus {
  core::BoundedOutBuf out_buf{};
  if (!core::BoundedOutBuf::from_c(out, &out_buf)) {
    return linapple_err_invalid_argument;
  }
  // Whatever card holds the slot answers for it, under either card's query id;
  // a slot whose card answers neither falls back to the descriptors, which
  // list what either card could mount.
  struct ExtensionSource {
    const char* id;
    uint32_t query_id;
  };
  const std::array<ExtensionSource, 2> sources = {{
      {"linapple.disk_II",
       static_cast<uint32_t>(disk_query_supported_extensions)},
      {"linapple.harddisk",
       static_cast<uint32_t>(harddisk_query_supported_extensions)},
  }};
  std::string list;
  for (const ExtensionSource& source : sources) {
    const uint32_t query_id = source.query_id;
    if (read_extension_list(
            [slot, query_id](void* buffer, size_t* size) -> PeripheralStatus {
              return peripheral_query(slot, query_id, buffer, size);
            },
            &list)) {
      return out_buf.write(list.c_str(), out_required);
    }
  }
  std::string joined;
  for (const ExtensionSource& source : sources) {
    const Peripheral* descriptor = peripheral_find_internal(source.id);
    if (descriptor == nullptr || descriptor->query == nullptr) {
      continue;
    }
    const uint32_t query_id = source.query_id;
    if (!read_extension_list(
            [descriptor, query_id](void* buffer,
                                   size_t* size) -> PeripheralStatus {
              return descriptor->query(nullptr, query_id, buffer, size);
            },
            &list)) {
      continue;
    }
    if (!joined.empty()) {
      joined += ';';
    }
    joined += list;
  }
  return out_buf.write(joined.c_str(), out_required);
}

auto linapple_is_supported_disk_image(const char* path) -> bool {
  if (path == nullptr || path[0] == '\0') {
    return false;
  }
  const char* ext = std::strrchr(path, '.');
  if (ext == nullptr) {
    return false;
  }
  // Both cards' descriptors, with no instance: what the machine could mount,
  // whether or not a card is in a slot right now.
  for (const char* id : {"linapple.disk_II", "linapple.harddisk"}) {
    Peripheral* descriptor = peripheral_find_internal(id);
    if (descriptor == nullptr || descriptor->query == nullptr) {
      continue;
    }
    const uint32_t query_id =
        (std::strcmp(id, "linapple.disk_II") == 0)
            ? static_cast<uint32_t>(disk_query_supported_extensions)
            : static_cast<uint32_t>(harddisk_query_supported_extensions);
    char list[256] = {};
    size_t exts_size = sizeof(list);
    if (descriptor->query(nullptr, query_id, list, &exts_size) ==
            peripheral_ok &&
        extension_matches_list(ext, list)) {
      return true;
    }
  }
  return false;
}

auto linapple_load_program(const char* path) -> int {
  if (path == nullptr || path[0] == '\0') {
    return static_cast<int>(program_load_not_a_program);
  }

  if (linapple_is_supported_disk_image(path)) {
    return static_cast<int>(program_load_not_a_program);
  }

  const auto res = program_loader_try_load(path);
  if (res == program_load_ok) {
    return 0;
  }
  if (res != program_load_not_a_program) {
    return static_cast<int>(res);
  }

  const auto raw_res = program_loader_load_raw(path, 0x0800);
  if (raw_res == program_load_ok) {
    return 0;
  }
  return static_cast<int>(raw_res);
}

auto linapple_insert_master_disk() -> int { return asset_insert_master_disk(); }

auto linapple_basic_sync_init(const char* file_path, int32_t line_mode)
    -> LinappleStatus {
  if (file_path == nullptr || file_path[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  if (line_mode != linapple_basic_line_explicit &&
      line_mode != linapple_basic_line_positional) {
    return linapple_err_invalid_argument;
  }
  basic_sync_init(file_path, static_cast<BasicLineMode>(line_mode));
  return linapple_ok;
}

auto linapple_basic_sync_shutdown() -> void { basic_sync_shutdown(); }

auto linapple_log_init() -> void { Logger::initialize(); }

auto linapple_log_destroy() -> void { Logger::destroy(); }

auto linapple_log_set_verbosity(int32_t level) -> LinappleStatus {
  if (level < linapple_log_silent || level > linapple_log_debug) {
    return linapple_err_invalid_argument;
  }
  Logger::set_verbosity(static_cast<LogLevel>(level));
  return linapple_ok;
}

auto linapple_log_write(int32_t level, const char* message) -> LinappleStatus {
  if (message == nullptr) {
    return linapple_err_invalid_argument;
  }
  switch (level) {
    case linapple_log_error:
      Logger::error("%s", message);
      return linapple_ok;
    case linapple_log_warning:
      Logger::warning("%s", message);
      return linapple_ok;
    case linapple_log_info:
      Logger::info("%s", message);
      return linapple_ok;
    case linapple_log_perf:
      Logger::perf("%s", message);
      return linapple_ok;
    case linapple_log_debug:
      Logger::debug("%s", message);
      return linapple_ok;
    default:
      return linapple_err_invalid_argument;
  }
}

// One batch cut at the cycles cards asked to be woken at: the Disk II and the
// Mockingboard keep an intra-frame mark against the batch's executed count,
// so the slices must continue one frame-relative count.
static auto internal_run_cycles(uint32_t cycles) -> uint32_t {
  if (cycles == 0) {
    return 0;
  }

  cpu_begin_frame(cycles);
  uint32_t executed_cycles = 0;
  do {
    peripheral_service_events(cpu_get_cumulative_cycles());
    executed_cycles = cpu_execute_slice(cycles, peripheral_next_event_cycle());
  } while (executed_cycles < cycles);

  peripheral_manager_think(executed_cycles);
  video_update_vbl(executed_cycles);

  return executed_cycles;
}

static auto run_frame_cycles(uint32_t cycles) -> uint32_t {
  if (!should_run_full_speed()) {
    return internal_run_cycles(cycles);
  }

  const bool disk_turbo = is_disk_turbo();
  uint32_t executed = 0;
  for (int i = 0; i < full_speed_disk_iterations; ++i) {
    executed += internal_run_cycles(cycles);
    if (disk_turbo && (!peripheral_is_any_active() || any_key_held())) {
      if (any_key_held() && !is_user_turbo()) {
        full_speed = false;
        was_turbo = false;
      }
      break;
    }
  }
  return executed;
}

auto linapple_run_frame(uint32_t cycles) -> uint32_t {
  if (system_state.mode != app_mode_running) {
    return 0;
  }

  const uint32_t executed = run_frame_cycles(cycles);

  peripheral_manager_on_vblank(true);
  basic_sync_update();

  if (!frontend_listens(linapple_frontend_cap_video)) {
    return executed;
  }
  // The frame lock is taken before the callbacks lock everywhere, so a
  // frontend holding the frame while it registers cannot deadlock delivery.
  const std::lock_guard<std::recursive_mutex> frame_lock(video_draw_mutex);
  const std::lock_guard<std::recursive_mutex> callbacks_lock(
      frontend_callbacks_mutex);
  if (!frontend_has(linapple_frontend_cap_video) || !video_is_frame_ready()) {
    return executed;
  }
  const LinappleFrameView view = {
      video_get_output_buffer(),
      video_frame_generation(),
      static_cast<int32_t>(video_width),
      static_cast<int32_t>(video_height),
      static_cast<int32_t>(video_width * bytes_per_pixel),
      0,
  };
  frontend_callbacks.on_video_frame(frontend_callbacks.ctx, &view);
  video_clear_frame_ready();
  return executed;
}

auto linapple_get_speed() -> uint32_t { return system_state.speed; }

auto linapple_set_speed(uint32_t speed) -> void {
  system_state.speed =
      std::min<uint32_t>(speed, static_cast<uint32_t>(emulation_speed_max));
}

auto linapple_speed_increase() -> uint32_t {
  system_state.speed = std::min<uint32_t>(
      system_state.speed + 2, static_cast<uint32_t>(emulation_speed_max));
  return system_state.speed;
}

auto linapple_speed_decrease() -> uint32_t {
  if (system_state.speed > emulation_speed_min) {
    system_state.speed -= 1;
  }
  return system_state.speed;
}

auto linapple_speed_reset() -> uint32_t {
  system_state.speed = emulation_speed_normal;
  return system_state.speed;
}

auto linapple_get_frame_cycles() -> uint32_t {
  const uint32_t base_cycles = (system_state.clks_per_frame > 0)
                                   ? system_state.clks_per_frame
                                   : clks_per_frame_ntsc;
  if (system_state.speed == emulation_speed_normal) {
    return base_cycles;
  }
  double multiplier = 1.0;
  if (system_state.speed < emulation_speed_normal) {
    multiplier =
        speed_subnormal_base +
        (static_cast<double>(system_state.speed) * speed_subnormal_scale);
  } else {
    multiplier = static_cast<double>(system_state.speed) / speed_normal_divisor;
  }
  return static_cast<uint32_t>(static_cast<double>(base_cycles) * multiplier);
}

auto linapple_get_turbo() -> bool { return user_turbo; }

auto linapple_set_turbo(bool turbo) -> void { user_turbo = turbo; }

auto linapple_toggle_turbo() -> bool {
  user_turbo = !user_turbo;
  return user_turbo;
}

auto linapple_set_disk_turbo(bool enabled) -> bool {
  const bool previous = disk_turbo_enabled;
  disk_turbo_enabled = enabled;
  return previous;
}

auto linapple_is_full_speed() -> bool { return full_speed; }

auto linapple_get_app_title(LinappleStringBuf out, size_t* out_required)
    -> LinappleStatus {
  core::BoundedOutBuf out_buf{};
  if (!core::BoundedOutBuf::from_c(out, &out_buf)) {
    return linapple_err_invalid_argument;
  }
  return out_buf.write(app_title != nullptr ? app_title : "", out_required);
}

auto linapple_get_clock_hz() -> double { return current_clk_6502; }

auto linapple_set_custom_rom(const uint8_t* data, size_t size)
    -> LinappleStatus {
  if (size > 0 && data == nullptr) {
    return linapple_err_invalid_argument;
  }
  mem_set_custom_rom_data(data, size);
  return linapple_ok;
}

auto linapple_get_mode() -> AppMode { return system_state.mode; }

// Debug and stepping are refused: setting them here would leave the core in a
// debugger mode with no debugger entered. linapple_debug_enter reaches them.
auto linapple_set_mode(int32_t mode) -> LinappleStatus {
  switch (mode) {
    case app_mode_logo:
    case app_mode_paused:
    case app_mode_running:
    case app_mode_exit:
      system_state.mode = static_cast<AppMode>(mode);
      return linapple_ok;
    default:
      return linapple_err_invalid_argument;
  }
}

namespace {

auto is_valid_snapshot_size(size_t size) noexcept -> bool {
  return size == snapshot_size_fixed_body || size == sizeof(Snapshot);
}

}  // namespace

auto linapple_snapshot_save_mem(void* buffer, size_t* size) -> LinappleStatus {
  if (size == nullptr) {
    return linapple_err_invalid_argument;
  }
  constexpr size_t required = sizeof(Snapshot);
  if (buffer == nullptr) {
    *size = required;
    return linapple_ok;
  }
  if (*size < required) {
    *size = required;
    return linapple_err_buffer_too_small;
  }
  auto snapshot = std::unique_ptr<Snapshot>(new Snapshot());
  snapshot_serialize(snapshot.get());
  std::memcpy(buffer, snapshot.get(), required);
  *size = required;
  return linapple_ok;
}

auto linapple_snapshot_load_mem(const void* buffer, size_t size)
    -> LinappleStatus {
  if (buffer == nullptr || !is_valid_snapshot_size(size)) {
    return linapple_err_invalid_argument;
  }
  auto snapshot = std::unique_ptr<Snapshot>(new Snapshot());
  std::memcpy(static_cast<void*>(snapshot.get()), buffer, size);
  if (snapshot->hdr.tag != static_cast<uint32_t>(snapshot_file_tag) ||
      snapshot->hdr.version != snapshot_version) {
    return linapple_err_invalid_argument;
  }
  if (!snapshot_deserialize(snapshot.get())) {
    return linapple_err_error;
  }
  return linapple_ok;
}

auto linapple_snapshot_save_file(const char* path) -> LinappleStatus {
  if (path == nullptr || path[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  auto snapshot = std::unique_ptr<Snapshot>(new Snapshot());
  snapshot_serialize(snapshot.get());

  // A unique sibling keeps a file of the user's own named <path>.tmp safe and
  // keeps the rename on one filesystem, so a crash leaves the old save whole.
  const std::string temp_pattern = std::string(path) + ".XXXXXX";
  std::vector<char> temp_name(temp_pattern.begin(), temp_pattern.end());
  temp_name.push_back('\0');
  const int fd = mkstemp(temp_name.data());
  if (fd < 0) {
    Logger::error("Failed to create save state file beside: %s\n", path);
    return linapple_err_io;
  }
  FilePtr file{fdopen(fd, "wb"), fclose};
  if (!file) {
    close(fd);
    unlink(temp_name.data());
    Logger::error("Failed to open save state file for writing: %s\n",
                  temp_name.data());
    return linapple_err_io;
  }
  const size_t written =
      fwrite(snapshot.get(), 1, sizeof(Snapshot), file.get());
  // Without the fsync the rename can reach the disk before the data does, and
  // a power cut then leaves an empty save in place of the old one.
  const bool synced =
      written == sizeof(Snapshot) && fflush(file.get()) == 0 && fsync(fd) == 0;
  const bool closed = fclose(file.release()) == 0;

  if (!synced || !closed) {
    unlink(temp_name.data());
    Logger::error(
        "Failed to write complete save state data to %s (wrote %zu of %zu "
        "bytes)\n",
        path, written, sizeof(Snapshot));
    return linapple_err_io;
  }
  if (std::rename(temp_name.data(), path) != 0) {
    unlink(temp_name.data());
    Logger::error("Failed to commit save state file to: %s\n", path);
    return linapple_err_io;
  }
  return linapple_ok;
}

auto linapple_snapshot_load_file(const char* path) -> LinappleStatus {
  if (path == nullptr || path[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  FilePtr file{fopen(path, "rb"), fclose};
  if (!file) {
    Logger::error("Failed to open save state file for reading: %s\n", path);
    return linapple_err_not_found;
  }
  auto snapshot = std::unique_ptr<Snapshot>(new Snapshot());
  const size_t bytes_read =
      fread(snapshot.get(), 1, sizeof(Snapshot), file.get());
  const bool at_end = (fgetc(file.get()) == EOF);
  file.reset();

  if (!at_end || !is_valid_snapshot_size(bytes_read)) {
    Logger::error(
        "Save state file %s is %s%zu bytes; a save state is %zu bytes, or %zu "
        "with the slot trailer\n",
        path, at_end ? "" : "more than ", bytes_read, snapshot_size_fixed_body,
        sizeof(Snapshot));
    return linapple_err_invalid_argument;
  }
  return linapple_snapshot_load_mem(snapshot.get(), bytes_read);
}

auto linapple_abi_version() -> int { return linapple_frontend_abi_version; }

auto linapple_video_get_mode() -> LinappleVideoMode {
  return static_cast<LinappleVideoMode>(videotype);
}

auto linapple_video_set_mode(int32_t mode) -> LinappleStatus {
  if (mode < linapple_video_mono_custom || mode >= linapple_video_num_modes) {
    return linapple_err_invalid_argument;
  }
  videotype = static_cast<uint32_t>(mode);
  video_reinitialize();
  return linapple_ok;
}

auto linapple_video_cycle_mode() -> LinappleVideoMode {
  videotype = (videotype + 1U) % static_cast<uint32_t>(VT_NUM_MODES);
  video_reinitialize();
  return static_cast<LinappleVideoMode>(videotype);
}

auto linapple_video_get_standard() -> LinappleVideoStandard {
  return system_state.video_scanner_ntsc ? linapple_video_standard_ntsc
                                         : linapple_video_standard_pal;
}

auto linapple_video_set_standard(int32_t standard) -> LinappleStatus {
  if (standard != linapple_video_standard_ntsc &&
      standard != linapple_video_standard_pal) {
    return linapple_err_invalid_argument;
  }
  const bool ntsc = (standard == linapple_video_standard_ntsc);
  system_state.video_scanner_ntsc = ntsc;
  system_state.clks_per_frame = ntsc ? clks_per_frame_ntsc : clks_per_frame_pal;
  current_clk_6502 = ntsc ? clock_6502_ntsc : clock_6502_pal;
  return linapple_ok;
}

auto linapple_video_get_cycles_per_frame() -> uint32_t {
  return system_state.clks_per_frame;
}

auto linapple_video_get_monochrome_rgb() -> uint32_t { return monochrome; }

auto linapple_video_set_monochrome_rgb(uint32_t rgb) -> void {
  monochrome = rgb;
}

namespace {
bool budget_video_mode = false;
}  // namespace

auto set_budget_video(bool b) -> void { budget_video_mode = b; }
auto get_budget_video() noexcept -> bool { return budget_video_mode; }

auto linapple_video_get_budget_mode() -> bool { return budget_video_mode; }

auto linapple_video_set_budget_mode(bool enabled) -> void {
  budget_video_mode = enabled;
}

auto linapple_video_get_show_leds() -> bool { return show_leds; }

auto linapple_video_set_show_leds(bool enabled) -> void { show_leds = enabled; }

auto linapple_video_redraw() -> void {
  video_realize_palette();
  video_redraw_screen();
}

auto linapple_video_display_logo() -> void { video_display_logo(); }

auto linapple_video_benchmark() -> void { video_benchmark(); }

auto linapple_video_is_frame_ready() -> bool { return video_is_frame_ready(); }

auto linapple_video_set_frame_ready(bool ready) -> void {
  video_set_frame_ready(ready);
}

namespace {

auto acquire_video_frame(LinappleFrameView* out, const uint32_t* (*render)())
    -> LinappleStatus {
  if (out == nullptr) {
    return linapple_err_invalid_argument;
  }
  if (video_frame_holder.load() == std::this_thread::get_id()) {
    return linapple_err_busy;
  }
  video_draw_mutex.lock();
  const uint32_t* pixels = render();
  if (pixels == nullptr) {
    video_draw_mutex.unlock();
    return linapple_err_error;
  }
  video_frame_holder.store(std::this_thread::get_id());
  out->pixels = pixels;
  out->frame_seq = video_frame_generation();
  out->width = static_cast<int32_t>(video_width);
  out->height = static_cast<int32_t>(video_height);
  out->pitch_bytes = static_cast<int32_t>(video_width * bytes_per_pixel);
  out->reserved = 0;
  return linapple_ok;
}

}  // namespace

auto linapple_video_acquire_frame(LinappleFrameView* out) -> LinappleStatus {
  return acquire_video_frame(
      out, []() -> const uint32_t* { return video_get_output_buffer(); });
}

auto linapple_video_acquire_frame_without_overlay(LinappleFrameView* out)
    -> LinappleStatus {
  return acquire_video_frame(out, video_render_without_overlay);
}

auto linapple_video_release_frame() -> LinappleStatus {
  if (video_frame_holder.load() != std::this_thread::get_id()) {
    return linapple_err_invalid_argument;
  }
  video_frame_holder.store(std::thread::id{});
  video_draw_mutex.unlock();
  return linapple_ok;
}

namespace {

auto apple2_text_row_offset(size_t row) -> uint16_t {
  static constexpr std::array<uint16_t, linapple_text_rows> row_offsets = {
      0x000, 0x080, 0x100, 0x180, 0x200, 0x280, 0x300, 0x380,
      0x028, 0x0A8, 0x128, 0x1A8, 0x228, 0x2A8, 0x328, 0x3A8,
      0x050, 0x0D0, 0x150, 0x1D0, 0x250, 0x2D0, 0x350, 0x3D0,
  };
  return row_offsets.at(row);
}

}  // namespace

auto linapple_video_read_text_screen(LinappleTextScreen* out) -> bool {
  if (out == nullptr) {
    return false;
  }
  constexpr uint16_t page1_base = 0x0400;
  constexpr uint16_t page2_offset = 0x0400;
  constexpr uint16_t cursor_x_addr = 0x0024;
  constexpr uint16_t cursor_y_addr = 0x0025;

  std::memset(out, 0, sizeof(*out));
  const bool is_80col = video_get_sw_80col();
  const bool text_page2 = video_get_sw_page2() && !video_get_sw_80store();
  const uint16_t page_base =
      static_cast<uint16_t>(page1_base + (text_page2 ? page2_offset : 0U));

  out->fg_rgb = video_resolve_text_fg_rgb();
  out->is_text = video_get_sw_text() ? 1 : 0;
  out->is_mixed = video_get_sw_mixed() ? 1 : 0;
  out->is_80col = is_80col ? 1 : 0;
  out->alt_charset = video_get_sw_alt_charset() ? 1 : 0;

  const uint8_t* cx = mem_get_main_ptr(cursor_x_addr);
  const uint8_t* cy = mem_get_main_ptr(cursor_y_addr);
  out->cursor_x = (cx != nullptr) ? *cx : 0;
  out->cursor_y = (cy != nullptr) ? *cy : 0;

  const size_t cols = is_80col ? 80U : 40U;
  for (size_t r = 0; r < linapple_text_rows; ++r) {
    const uint16_t row_base =
        static_cast<uint16_t>(page_base + apple2_text_row_offset(r));
    for (size_t c = 0; c < cols; ++c) {
      const uint8_t* ptr = nullptr;
      if (is_80col) {
        const uint16_t addr = static_cast<uint16_t>(row_base + (c / 2U));
        ptr = (c % 2U == 0U) ? mem_get_aux_ptr(addr) : mem_get_main_ptr(addr);
      } else {
        const uint16_t addr = static_cast<uint16_t>(row_base + c);
        ptr = mem_get_main_ptr(addr);
      }
      out->cells[r][c] = (ptr != nullptr) ? *ptr : 0xA0U;
    }
  }
  return true;
}

auto linapple_video_get_switches(LinappleVideoSwitches* out) -> bool {
  if (out == nullptr) {
    return false;
  }
  std::memset(out, 0, sizeof(*out));
  out->is_text = video_get_sw_text() ? 1 : 0;
  out->is_mixed = video_get_sw_mixed() ? 1 : 0;
  out->is_hires = video_get_sw_hires() ? 1 : 0;
  out->is_dhires = video_get_sw_dhires() ? 1 : 0;
  out->is_80col = video_get_sw_80col() ? 1 : 0;
  out->is_page2 = video_get_sw_page2() ? 1 : 0;
  out->alt_charset = video_get_sw_alt_charset() ? 1 : 0;
  return true;
}

auto linapple_video_set_status_leds(uint8_t fdd1_led, uint8_t fdd2_led,
                                    uint8_t hdd_led, int show_frames) -> void {
  video_set_status_leds(fdd1_led, fdd2_led, hdd_led, show_frames);
}

auto linapple_video_get_status_cycle() -> int { return status_cycle; }

auto linapple_debug_is_enabled() -> bool {
  return linapple_debug_is_available() && !system_state.disable_debugger;
}

auto linapple_debug_set_enabled(bool enabled) -> void {
  system_state.disable_debugger = !enabled;
}

auto linapple_debug_enter() -> void {
  if (!linapple_debug_is_enabled()) {
    return;
  }
  debug_begin();
}

auto linapple_debug_exit() -> void { debug_end(); }

auto linapple_debug_break() -> void {
  if (!linapple_debug_is_enabled()) {
    return;
  }
  if (system_state.mode != app_mode_debug) {
    debug_begin();
  }
}

auto linapple_debug_refresh(bool reinit_disasm) -> void {
  if (!linapple_debug_is_available()) {
    return;
  }
  debug_display(reinit_disasm);
}

auto linapple_debug_is_viewing_video() -> bool {
  uint32_t mode = 0;
  return debug_get_video_mode(&mode);
}

auto linapple_debug_send_key(int key) -> void {
  if (!linapple_debug_is_available()) {
    return;
  }
  debugger_process_key(key);
}

auto linapple_debug_mouse_click(int32_t x, int32_t y) -> void {
  if (!linapple_debug_is_available()) {
    return;
  }
  debugger_mouse_click(static_cast<int>(x), static_cast<int>(y));
}

auto linapple_config_load(const char* path) -> LinappleStatus {
  if (path == nullptr || path[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  return Configuration::instance().load(path) ? linapple_ok : linapple_err_io;
}

auto linapple_config_save() -> LinappleStatus {
  return Configuration::instance().save() ? linapple_ok : linapple_err_io;
}

auto linapple_config_set_path(const char* path) -> LinappleStatus {
  if (path == nullptr || path[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  Configuration::instance().set_path(path);
  return linapple_ok;
}

auto linapple_config_get_path(LinappleStringBuf out, size_t* out_required)
    -> LinappleStatus {
  core::BoundedOutBuf out_buf{};
  if (!core::BoundedOutBuf::from_c(out, &out_buf)) {
    return linapple_err_invalid_argument;
  }
  const std::string& path = Configuration::instance().get_path();
  return out_buf.write(path.c_str(), out_required);
}

auto linapple_config_get_string(const char* section, const char* key,
                                LinappleStringBuf out, size_t* out_required)
    -> LinappleStatus {
  if (section == nullptr || key == nullptr || section[0] == '\0' ||
      key[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  core::BoundedOutBuf out_buf{};
  if (!core::BoundedOutBuf::from_c(out, &out_buf)) {
    return linapple_err_invalid_argument;
  }
  std::string value;
  if (!config_load_string(section, key, &value)) {
    return linapple_err_not_found;
  }
  return out_buf.write(value.c_str(), out_required);
}

auto linapple_config_set_string(const char* section, const char* key,
                                const char* value) -> LinappleStatus {
  if (section == nullptr || key == nullptr || value == nullptr ||
      section[0] == '\0' || key[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  Configuration::instance().set_string(section, key, value);
  return linapple_ok;
}

auto linapple_config_get_int(const char* section, const char* key, int32_t* out)
    -> LinappleStatus {
  if (section == nullptr || key == nullptr || out == nullptr ||
      section[0] == '\0' || key[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  uint32_t raw = 0;
  if (!config_load_int(section, key, &raw)) {
    return linapple_err_not_found;
  }
  *out = static_cast<int32_t>(raw);
  return linapple_ok;
}

auto linapple_config_set_int(const char* section, const char* key,
                             int32_t value) -> LinappleStatus {
  if (section == nullptr || key == nullptr || section[0] == '\0' ||
      key[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  Configuration::instance().set_int(section, key, static_cast<int>(value));
  return linapple_ok;
}

auto linapple_config_get_bool(const char* section, const char* key, bool* out)
    -> LinappleStatus {
  if (section == nullptr || key == nullptr || out == nullptr ||
      section[0] == '\0' || key[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  bool val = false;
  if (!config_load_bool(section, key, &val)) {
    return linapple_err_not_found;
  }
  *out = val;
  return linapple_ok;
}

auto linapple_config_set_bool(const char* section, const char* key, bool value)
    -> LinappleStatus {
  return linapple_config_set_int(section, key, value ? 1 : 0);
}

auto linapple_config_enum_section(const char* section,
                                  LinappleConfigEntryCallback cb, void* ctx)
    -> LinappleStatus {
  if (section == nullptr || cb == nullptr || section[0] == '\0') {
    return linapple_err_invalid_argument;
  }
  const auto& data = Configuration::instance().data;
  const auto it = data.find(section);
  if (it == data.end()) {
    return linapple_err_not_found;
  }
  const std::vector<std::pair<std::string, std::string>> snapshot(
      it->second.begin(), it->second.end());
  for (const auto& entry : snapshot) {
    cb(ctx, entry.first.c_str(), entry.second.c_str());
  }
  return linapple_ok;
}

auto linapple_register_frontend_callbacks(
    const LinappleFrontendCallbacks* callbacks) -> LinappleStatus {
  LinappleFrontendCallbacks incoming{};
  if (callbacks != nullptr) {
    if (callbacks->abi_version != linapple_frontend_abi_version) {
      return linapple_err_abi_mismatch;
    }
    const uint32_t size = callbacks->struct_size;
    if (std::find(frontend_descriptor_sizes.begin(),
                  frontend_descriptor_sizes.end(),
                  size) == frontend_descriptor_sizes.end()) {
      return linapple_err_invalid_argument;
    }
    std::memcpy(&incoming, callbacks, size);
    const LinappleStatus status = validate_frontend_callbacks(incoming);
    if (status != linapple_ok) {
      return status;
    }
  }

  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  frontend_callbacks = incoming;
  frontend_capabilities.store(incoming.capabilities, std::memory_order_release);
  const bool wants_log = frontend_has(linapple_frontend_cap_log);
  if (wants_log != frontend_log_forwarding) {
    Logger::set_callback(wants_log ? forward_log : nullptr);
    frontend_log_forwarding = wants_log;
  }
  // A frontend registers after the core has already placed the speaker and
  // the slot cards, so it would otherwise never hear of them.
  if (frontend_has(linapple_frontend_cap_audio)) {
    peripheral_announce_audio_sources();
  }
  return linapple_ok;
}

auto linapple_get_machine_type() -> LinappleMachineType {
  return static_cast<LinappleMachineType>(current_apple2_type);
}

auto linapple_set_machine_type(int32_t type) -> LinappleStatus {
  if (!is_valid_machine_type(type)) {
    return linapple_err_invalid_argument;
  }
  current_apple2_type = static_cast<Apple2Type>(type);
  return linapple_ok;
}

auto linapple_get_keyboard_language() -> LinappleLanguage {
  return static_cast<LinappleLanguage>(current_language);
}

auto linapple_set_keyboard_language(int32_t lang) -> LinappleStatus {
  if (!is_valid_language(lang)) {
    return linapple_err_invalid_argument;
  }
  current_language = static_cast<Apple2Language>(lang);
  return linapple_ok;
}

auto linapple_set_key(uint32_t host_key, uint8_t apple_code, bool down)
    -> void {
  const KeyboardKeyEvent ev = {
      host_key,
      apple_code,
      static_cast<uint8_t>(down ? 1 : 0),
      {0, 0, 0, 0, 0, 0},
  };
  peripheral_command(0, keyboard_cmd_key, &ev, sizeof(ev));
}

auto linapple_set_key_state(uint8_t apple_code, bool down) -> void {
  linapple_set_key(apple_code, apple_code, down);
}

auto linapple_set_rept(bool down) -> void {
  const uint8_t level = down ? 1 : 0;
  peripheral_command(0, keyboard_cmd_rept, &level, sizeof(level));
}

// The Apple keys and shift are switches on the motherboard's lines, not codes
// in the card's latch, so the card's release covers only the matrix keys.
auto linapple_set_key_release_all() -> void {
  peripheral_command(0, keyboard_cmd_release_all, nullptr, 0);
  linapple_set_modifiers(false, false, false, false);
}

namespace {

struct HostModifierLevels {
  bool shift = false;
  bool ctrl = false;
  bool open_apple = false;
  bool solid_apple = false;
};

HostModifierLevels modifier_levels;
bool rocker_switch = false;

}  // namespace

auto linapple_get_modifiers(bool* shift, bool* ctrl, bool* open_apple,
                            bool* solid_apple) -> void {
  if (shift != nullptr) {
    *shift = modifier_levels.shift;
  }
  if (ctrl != nullptr) {
    *ctrl = modifier_levels.ctrl;
  }
  if (open_apple != nullptr) {
    *open_apple = modifier_levels.open_apple;
  }
  if (solid_apple != nullptr) {
    *solid_apple = modifier_levels.solid_apple;
  }
}

auto linapple_set_rocker_switch(bool local) -> void {
  rocker_switch = local;
  video_set_rocker_switch(local);
}

auto linapple_get_rocker_switch() -> bool { return rocker_switch; }

// The //e wires Open Apple and Solid Apple in parallel with the connector's
// PB0 and PB1, and the shift-key mod runs shift to PB2 (Apple IIe Technical
// Reference Manual, pp. 13 and 41), so the levels are the keyboard's side of
// a wired-OR with a controller's buttons on every model. Shift and control
// themselves are already in the code the host translated.
auto linapple_set_modifiers(bool shift, bool ctrl, bool open_apple,
                            bool solid_apple) -> void {
  modifier_levels.shift = shift;
  modifier_levels.ctrl = ctrl;
  modifier_levels.open_apple = open_apple;
  modifier_levels.solid_apple = solid_apple;
  switch_inputs_set_level(0, switch_source_keyboard, open_apple);
  switch_inputs_set_level(1, switch_source_keyboard, solid_apple);
  switch_inputs_set_level(2, switch_source_keyboard, shift);
}

auto linapple_set_game_switch(uint8_t line, bool down) -> void {
  switch_inputs_set_level(line, switch_source_connector, down);
}

auto linapple_set_game_pulldowns(uint8_t mask) -> void {
  switch_inputs_set_connector_pulldowns(mask);
}

auto linapple_set_shift_key_mod(bool jumper_in) -> void {
  switch_inputs_set_shift_key_mod(jumper_in);
}

auto linapple_mouse_find_slot() -> int {
  for (int slot = 1; slot < num_slots; ++slot) {
    uint8_t active = 0;
    size_t size = sizeof(active);
    if (peripheral_query_by_id(slot, "linapple.mouse", mouse_query_is_active,
                               &active, &size) == peripheral_ok) {
      return slot;
    }
  }
  return 0;
}

auto linapple_mouse_set_button(int slot, uint8_t button, bool down)
    -> LinappleStatus {
  if (slot < 1 || slot >= num_slots) {
    return linapple_err_invalid_argument;
  }
  const MouseButtonPayload payload{
      button, static_cast<uint8_t>(down ? 1 : 0), {0, 0}};
  return peripheral_command_by_id(slot, "linapple.mouse", mouse_cmd_set_button,
                                  &payload, sizeof(payload)) == peripheral_ok
             ? linapple_ok
             : linapple_err_not_found;
}

auto linapple_mouse_move(int slot, int32_t dx, int32_t dy) -> LinappleStatus {
  if (slot < 1 || slot >= num_slots) {
    return linapple_err_invalid_argument;
  }
  const MouseMovePayload payload{dx, dy};
  return peripheral_command_by_id(slot, "linapple.mouse", mouse_cmd_move,
                                  &payload, sizeof(payload)) == peripheral_ok
             ? linapple_ok
             : linapple_err_not_found;
}

auto linapple_mouse_get_position(int slot, LinappleMousePosition* out)
    -> LinappleStatus {
  if (slot < 1 || slot >= num_slots || out == nullptr) {
    return linapple_err_invalid_argument;
  }
  MousePositionReport card{};
  size_t size = sizeof(card);
  if (peripheral_query_by_id(slot, "linapple.mouse", mouse_query_position,
                             &card, &size) != peripheral_ok) {
    return linapple_err_not_found;
  }
  out->x = card.x;
  out->y = card.y;
  out->min_x = card.min_x;
  out->max_x = card.max_x;
  out->min_y = card.min_y;
  out->max_y = card.max_y;
  out->tracking = card.tracking;
  out->reserved[0] = 0;
  out->reserved[1] = 0;
  out->reserved[2] = 0;
  return linapple_ok;
}

auto linapple_joystick_set_axis(uint8_t joy_num, uint8_t axis, uint8_t position)
    -> LinappleStatus {
  if (joy_num > 1 || axis > 1) {
    return linapple_err_invalid_argument;
  }
  const JoystickAxisPayload payload{joy_num, axis, position, 0};
  return peripheral_command(0, JOYSTICK_CMD_SET_AXIS, &payload,
                            sizeof(payload)) == peripheral_ok
             ? linapple_ok
             : linapple_err_not_found;
}

auto linapple_serial_set_switches(int slot, uint8_t sw1, uint8_t sw2)
    -> LinappleStatus {
  if (slot < 1 || slot >= num_slots) {
    return linapple_err_invalid_argument;
  }
  const SuperSerialSwitches switches{sw1, sw2};
  if (peripheral_command_by_id(slot, "linapple.ssc",
                               SUPER_SERIAL_CMD_SET_SWITCHES, &switches,
                               sizeof(switches)) != peripheral_ok) {
    return linapple_err_not_found;
  }
  peripheral_manager_think(0);
  return linapple_ok;
}

namespace {

auto copy_fits_abi(char* dest, size_t dest_size, const char* src) -> bool {
  if (src == nullptr || std::strlen(src) >= dest_size) {
    return false;
  }
  util_safe_strcpy(dest, src, dest_size);
  return true;
}

auto run_storage_cmd_abi(int slot, const char* peripheral_id, uint32_t cmd_id,
                         const void* data, size_t size) -> int32_t {
  int32_t result = 0;
  if (peripheral_command_sync(slot, peripheral_id, cmd_id, data, size,
                              &result) != linapple_ok) {
    return linapple_storage_err_invalid_argument;
  }
  if (result < storage_err_none || result > storage_err_unsupported) {
    return linapple_storage_err_unsupported;
  }
  return result;
}

}  // namespace

auto linapple_storage_get_info(int slot, const char* peripheral_id,
                               LinappleStorageInfo* out) -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out == nullptr) {
    return linapple_err_invalid_argument;
  }
  PeripheralStorageInfo info{};
  size_t info_size = sizeof(info);
  if (peripheral_query_by_id(slot, peripheral_id, PERIPHERAL_QUERY_STORAGE_INFO,
                             &info, &info_size) != peripheral_ok ||
      info_size != sizeof(info) ||
      info.abi_version != peripheral_storage_abi_version) {
    return linapple_err_not_found;
  }
  std::memset(out, 0, sizeof(*out));
  out->unit_count = info.unit_count;
  out->capabilities = info.capabilities;
  util_safe_strcpy(out->controller_label, info.controller_label,
                   sizeof(out->controller_label));
  util_safe_strcpy(out->supported_extensions, info.supported_extensions,
                   sizeof(out->supported_extensions));
  return linapple_ok;
}

auto linapple_storage_query_unit(int slot, const char* peripheral_id,
                                 uint8_t unit, LinappleStorageUnitStatus* out)
    -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out == nullptr) {
    return linapple_err_invalid_argument;
  }
  peripheral_manager_think(0);
  PeripheralStorageUnitStatus raw{};
  raw.unit_index = unit;
  size_t raw_size = sizeof(raw);
  if (peripheral_query_by_id(slot, peripheral_id, PERIPHERAL_QUERY_STORAGE_UNIT,
                             &raw, &raw_size) != peripheral_ok ||
      raw_size != sizeof(raw)) {
    return linapple_err_not_found;
  }
  std::memset(out, 0, sizeof(*out));
  out->unit_index = raw.unit_index;
  out->activity_seq = raw.activity_seq;
  out->last_error = raw.last_error;
  out->loaded = raw.loaded;
  out->write_protected = raw.write_protected;
  out->activity = raw.activity;
  util_safe_strcpy(out->unit_label, raw.unit_label, sizeof(out->unit_label));
  util_safe_strcpy(out->display_name, raw.display_name,
                   sizeof(out->display_name));
  util_safe_strcpy(out->full_path, raw.full_path, sizeof(out->full_path));
  return linapple_ok;
}

auto linapple_storage_mount(int slot, const char* peripheral_id, uint8_t unit,
                            const char* path, bool write_protected) -> int32_t {
  PeripheralStorageMountCmd cmd{};
  if (!copy_fits_abi(cmd.path, sizeof(cmd.path), path)) {
    return linapple_storage_err_invalid_argument;
  }
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  return run_storage_cmd_abi(slot, peripheral_id, PERIPHERAL_CMD_STORAGE_MOUNT,
                             &cmd, sizeof(cmd));
}

auto linapple_storage_eject(int slot, const char* peripheral_id, uint8_t unit)
    -> int32_t {
  PeripheralStorageEjectCmd cmd{};
  cmd.unit = unit;
  return run_storage_cmd_abi(slot, peripheral_id, PERIPHERAL_CMD_STORAGE_EJECT,
                             &cmd, sizeof(cmd));
}

auto linapple_storage_set_protect(int slot, const char* peripheral_id,
                                  uint8_t unit, bool write_protected)
    -> int32_t {
  PeripheralStorageProtectCmd cmd{};
  cmd.unit = unit;
  cmd.write_protected = write_protected ? 1 : 0;
  return run_storage_cmd_abi(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_SET_PROTECT, &cmd,
                             sizeof(cmd));
}

auto linapple_storage_swap_units(int slot, const char* peripheral_id,
                                 uint8_t unit_a, uint8_t unit_b) -> int32_t {
  PeripheralStorageSwapCmd cmd{};
  cmd.unit_a = unit_a;
  cmd.unit_b = unit_b;
  return run_storage_cmd_abi(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_SWAP_UNITS, &cmd,
                             sizeof(cmd));
}

auto linapple_storage_create_image(int slot, const char* peripheral_id,
                                   const char* format_name, const char* path)
    -> int32_t {
  PeripheralStorageCreateCmd cmd{};
  if (!copy_fits_abi(cmd.format_name, sizeof(cmd.format_name), format_name) ||
      !copy_fits_abi(cmd.path, sizeof(cmd.path), path)) {
    return linapple_storage_err_invalid_argument;
  }
  return run_storage_cmd_abi(slot, peripheral_id,
                             PERIPHERAL_CMD_STORAGE_CREATE_IMAGE, &cmd,
                             sizeof(cmd));
}

auto linapple_storage_format_count(int slot, const char* peripheral_id,
                                   uint32_t* out_count) -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out_count == nullptr) {
    return linapple_err_invalid_argument;
  }
  uint32_t count = 0;
  size_t sz = sizeof(count);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_STORAGE_FORMAT_COUNT, &count,
                             &sz) != peripheral_ok ||
      sz != sizeof(count)) {
    return linapple_err_not_found;
  }
  *out_count = count;
  return linapple_ok;
}

auto linapple_storage_get_format(int slot, const char* peripheral_id,
                                 uint32_t index, LinappleStorageFormatInfo* out)
    -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out == nullptr) {
    return linapple_err_invalid_argument;
  }
  PeripheralStorageFormatInfo raw{};
  raw.index = index;
  size_t sz = sizeof(raw);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_STORAGE_FORMAT_INFO, &raw,
                             &sz) != peripheral_ok ||
      sz != sizeof(raw)) {
    return linapple_err_not_found;
  }
  std::memset(out, 0, sizeof(*out));
  out->index = raw.index;
  out->capabilities = raw.capabilities;
  util_safe_strcpy(out->name, raw.name, sizeof(out->name));
  return linapple_ok;
}

auto linapple_storage_error_message(int32_t err) -> const char* {
  return storage_error_message(err);
}

auto linapple_controls_count(int slot, const char* peripheral_id,
                             uint32_t* out_count) -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out_count == nullptr) {
    return linapple_err_invalid_argument;
  }
  uint32_t count = 0;
  size_t sz = sizeof(count);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_CONTROLS_COUNT, &count,
                             &sz) != peripheral_ok ||
      sz != sizeof(count)) {
    return linapple_err_not_found;
  }
  *out_count = count;
  return linapple_ok;
}

auto linapple_controls_get_info(int slot, const char* peripheral_id,
                                uint32_t index, LinappleControlInfo* out)
    -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out == nullptr) {
    return linapple_err_invalid_argument;
  }
  PeripheralControlInfo raw{};
  raw.index = index;
  size_t sz = sizeof(raw);
  if (peripheral_query_by_id(slot, peripheral_id, PERIPHERAL_QUERY_CONTROL_INFO,
                             &raw, &sz) != peripheral_ok ||
      sz != sizeof(raw) || raw.abi_version != peripheral_controls_abi_version) {
    return linapple_err_not_found;
  }
  std::memset(out, 0, sizeof(*out));
  out->index = raw.index;
  out->type = raw.type;
  out->flags = raw.flags;
  out->int_min = raw.int_min;
  out->int_max = raw.int_max;
  out->int_default = raw.int_default;
  out->choice_count =
      std::min<uint32_t>(raw.choice_count, linapple_control_max_choices);
  util_safe_strcpy(out->key, raw.key, sizeof(out->key));
  util_safe_strcpy(out->label, raw.label, sizeof(out->label));
  util_safe_strcpy(out->description, raw.description, sizeof(out->description));
  for (uint32_t i = 0; i < out->choice_count; ++i) {
    util_safe_strcpy(out->choices[i], raw.choices[i], sizeof(out->choices[i]));
  }
  return linapple_ok;
}

auto linapple_controls_get_value(int slot, const char* peripheral_id,
                                 uint32_t index, LinappleControlValue* out)
    -> LinappleStatus {
  if (slot < 0 || slot >= num_slots || peripheral_id == nullptr ||
      out == nullptr) {
    return linapple_err_invalid_argument;
  }
  PeripheralControlValue raw{};
  raw.index = index;
  size_t sz = sizeof(raw);
  if (peripheral_query_by_id(slot, peripheral_id,
                             PERIPHERAL_QUERY_CONTROL_VALUE, &raw,
                             &sz) != peripheral_ok ||
      sz != sizeof(raw)) {
    return linapple_err_not_found;
  }
  std::memset(out, 0, sizeof(*out));
  out->index = raw.index;
  out->type = raw.type;
  out->int_value = raw.int_value;
  util_safe_strcpy(out->text_value, raw.text_value, sizeof(out->text_value));
  return linapple_ok;
}

auto linapple_controls_set(int slot, const char* peripheral_id, const char* key,
                           uint32_t type, int32_t int_value,
                           const char* text_value) -> int32_t {
  PeripheralControlSetCmd cmd{};
  const char* safe_text = (text_value != nullptr) ? text_value : "";
  if (key == nullptr || !copy_fits_abi(cmd.key, sizeof(cmd.key), key) ||
      !copy_fits_abi(cmd.text_value, sizeof(cmd.text_value), safe_text)) {
    return linapple_controls_err_invalid_argument;
  }
  cmd.type = type;
  cmd.int_value = int_value;
  int32_t result = 0;
  if (peripheral_command_sync(slot, peripheral_id, PERIPHERAL_CMD_CONTROL_SET,
                              &cmd, sizeof(cmd), &result) != linapple_ok) {
    return linapple_controls_err_invalid_argument;
  }
  if (result < controls_err_none || result > controls_err_invalid_argument) {
    return linapple_controls_err_unknown_key;
  }
  return result;
}

auto linapple_controls_error_message(int32_t err) -> const char* {
  return controls_error_message(err);
}

// GUI frontends override these with strong definitions; the shared core and
// the frontends without a status area or debugger window link these.
auto core_notify_status_refresh(uint32_t reasons) -> void {
  if (reasons == 0U || !frontend_listens(linapple_frontend_cap_status)) {
    return;
  }
  const std::lock_guard<std::recursive_mutex> lock(frontend_callbacks_mutex);
  if (frontend_has(linapple_frontend_cap_status)) {
    frontend_callbacks.on_status_refresh(frontend_callbacks.ctx, reasons);
  }
}
