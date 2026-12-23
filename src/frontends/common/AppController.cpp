// SPDX-License-Identifier: GPL-2.0-only
#include "common/AppController.h"

#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "common/AppArgs.h"
#include "common/AppConfig.h"
#include "common/AppEnvironment.h"
#include "common/ControlSocket.h"
#include "common/FrontendConfig.h"
#include "common/FrontendLog.h"
#include "common/FrontendState.h"
#include "common/HarddiskFrontend.h"
#include "common/HostSink.h"
#include "common/JoystickConfig.h"
#include "common/KeyboardTranslator.h"
#include "common/PrinterFrontend.h"
#include "common/SaveStateManager.h"
#include "common/StorageFrontend.h"
#include "common/SuperSerialFrontend.h"
#include "linapple/LinAppleCore.h"
#include "util/Util_Path.h"
#include "util/Util_Text.h"

static bool initialized = false;

constexpr float min_screen_factor = 0.25F;
constexpr float max_screen_factor = 8.0F;
constexpr int slot_count = 8;
constexpr const char* harddisk_card_id = "linapple.harddisk";

// The drive index of the first hard disk image the command line named, or -1.
static auto first_harddisk_from_args(const AppConfig& config) -> int {
  for (size_t i = 0; i < config.harddisk_path.size(); ++i) {
    if (config.harddisk_path_from_args.at(i) &&
        config.harddisk_path.at(i).at(0) != '\0') {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// Reads [Slots] the way the card registration does: a slot the file leaves
// out keeps its factory card, and slot 1's factory card is the printer. The
// file a printer sink writes is named from this, never from which card
// happened to print first.
static auto lowest_configured_printer_slot() -> int {
  for (int slot = 1; slot < slot_count; ++slot) {
    const std::string key = "Slot " + std::to_string(slot);
    std::string name;
    if (!frontend_config::load_string("Slots", key.c_str(), &name)) {
      name = slot == 1 ? "linapple.printer" : "";
    }
    if (name.empty() || name == "None") {
      continue;
    }
    LinapplePeripheralInfo card{};
    if (linapple_peripheral_find_info(name.c_str(), &card) == linapple_ok &&
        std::strcmp(card.id, "linapple.printer") == 0) {
      return slot;
    }
  }
  return 0;
}

// The printer is told its settings once the save-state directory is known,
// because the first byte printed is what opens the file, and a relative
// filename resolves against that directory.
static auto configure_printer_sink() -> void {
  PrinterFrontendSettings settings{};
  settings.filename = "Printer.txt";
  frontend_config::load_string("Configuration",
                               frontend_config::key_pprinter_filename,
                               &settings.filename);
  uint32_t append = 1;
  frontend_config::load_int("Configuration",
                            frontend_config::key_printer_append, &append);
  uint32_t eight_bit = 0;
  frontend_config::load_int("Configuration",
                            frontend_config::key_printer_eight_bit, &eight_bit);
  settings.append = append != 0;
  settings.eight_bit = eight_bit != 0;
  settings.base_dir = frontend_state.save_state_dir.data();
  settings.primary_slot = lowest_configured_printer_slot();
  printer_frontend_install(settings);
}

// After the cards exist: the switch rows go through a card's command queue,
// and the device sits behind whichever slot took them.
static auto configure_serial_port() -> void {
  SuperSerialFrontendSettings settings{};
  frontend_config::load_string(frontend_config::sec_configuration,
                               frontend_config::key_serial_port,
                               &settings.port);
  frontend_config::load_string(frontend_config::sec_configuration,
                               frontend_config::key_serial_switches_1,
                               &settings.switches_1);
  frontend_config::load_string(frontend_config::sec_configuration,
                               frontend_config::key_serial_switches_2,
                               &settings.switches_2);
  settings.base_dir = frontend_state.save_state_dir.data();
  super_serial_frontend_configure(settings);
}

// The sink goes in first so a re-initialisation closes the previous run's
// devices through it before their settings change.
static auto install_host_sink() -> void {
  host_sink_install();
  configure_printer_sink();
  configure_serial_port();
}

static auto initialize_directory(const char* reg_key, char* target_buffer,
                                 size_t buffer_size) -> void {
  std::string path = frontend_config::get_string("Preferences", reg_key);
  if (path.empty()) {
    path = Path::get_user_data_dir();
  }
  if (path.empty()) {
    return;
  }

  while (path.size() > 1 && path.back() == '/') {
    path.pop_back();
  }
  util_safe_strcpy(target_buffer, path.c_str(), buffer_size);
  // The helper creates the directory before each separator, so the leaf is
  // only made when the path ends in one.
  Path::ensure_dir_exists(path + "/");
}

static auto load_custom_rom(const char* rom_path) -> bool {
  if (rom_path == nullptr || *rom_path == '\0') {
    linapple_set_custom_rom(nullptr, 0);
    return true;
  }

  std::string path_to_open = rom_path;
  FilePtr f{std::fopen(path_to_open.c_str(), "rb"), std::fclose};
  if (!f) {
    std::string resolved = Path::find_data_file(rom_path);
    if (!resolved.empty()) {
      path_to_open = resolved;
      f = FilePtr{std::fopen(path_to_open.c_str(), "rb"), std::fclose};
    }
  }
  if (!f) {
    frontend_log::error("\nError: Unable to open custom ROM file: %s\n\n",
                        rom_path);
    linapple_set_custom_rom(nullptr, 0);
    return false;
  }

  constexpr int64_t max_rom_file_size = 65536;
  int64_t fsize = Path::file_size(f.get());
  constexpr int64_t apple2_min_rom_size = 12288;
  if (fsize < apple2_min_rom_size || fsize > max_rom_file_size) {
    frontend_log::error(
        "\nError: Invalid custom ROM file size (%ld bytes, expected at least "
        "%u bytes): %s\n\n",
        static_cast<long>(fsize),
        static_cast<unsigned int>(apple2_min_rom_size), rom_path);
    linapple_set_custom_rom(nullptr, 0);
    return false;
  }

  std::vector<uint8_t> custom_rom_buffer(static_cast<size_t>(fsize));
  if (std::fread(custom_rom_buffer.data(), 1, custom_rom_buffer.size(),
                 f.get()) != custom_rom_buffer.size()) {
    frontend_log::error("\nError: Failed to read custom ROM file: %s\n\n",
                        rom_path);
    linapple_set_custom_rom(nullptr, 0);
    return false;
  }

  linapple_set_custom_rom(custom_rom_buffer.data(), custom_rom_buffer.size());
  return true;
}

static auto apply_screen_factor() -> void {
  std::string factor_str;
  if (!frontend_config::load_string("Configuration", "Screen factor",
                                    &factor_str) &&
      !frontend_config::load_string("Configuration", "Screen Factor",
                                    &factor_str) &&
      !frontend_config::load_string("Preferences", "Screen factor",
                                    &factor_str) &&
      !frontend_config::load_string("Preferences", "Screen Factor",
                                    &factor_str)) {
    return;
  }

  try {
    float factor = std::stof(factor_str);
    if (factor >= min_screen_factor && factor <= max_screen_factor) {
      frontend_state.screen_width =
          static_cast<int>(static_cast<float>(linapple_video_width) * factor);
      frontend_state.screen_height =
          static_cast<int>(static_cast<float>(linapple_video_height) * factor);
    }
  } catch (const std::exception&) {
    (void)factor_str;
  }
}

static auto autoload_startup_disks(const AppConfig* config) -> void {
  uint32_t autoload = 0;
  bool has_autoload =
      frontend_config::load_int(
          "Configuration", frontend_config::key_slot6_autoload, &autoload) ||
      frontend_config::load_int(
          "Preferences", frontend_config::key_slot6_autoload, &autoload) ||
      frontend_config::load_int("Slots", frontend_config::key_slot6_autoload,
                                &autoload);

  std::string disk1;
  bool has_disk1 =
      (config->disk_path.at(0).at(0) != '\0') ||
      frontend_config::load_string("Slots", frontend_config::key_disk_image1,
                                   &disk1) ||
      frontend_config::load_string("Configuration",
                                   frontend_config::key_disk_image1, &disk1) ||
      frontend_config::load_string("Preferences",
                                   frontend_config::key_disk_image1, &disk1);

  if (config->disk_path.at(0).at(0) != '\0') {
    return;
  }

  if (!has_autoload || autoload == 0 || !has_disk1 || disk1.empty()) {
    static_cast<void>(linapple_insert_master_disk());
    return;
  }

  const int disk_slot = storage_frontend_disk_slot();
  (void)storage_frontend_mount(disk_slot, storage_disk_ii_id, 0, disk1.c_str(),
                               false);

  std::string disk2;
  if ((frontend_config::load_string("Slots", frontend_config::key_disk_image2,
                                    &disk2) ||
       frontend_config::load_string("Configuration",
                                    frontend_config::key_disk_image2, &disk2) ||
       frontend_config::load_string(
           "Preferences", frontend_config::key_disk_image2, &disk2)) &&
      (!disk2.empty())) {
    (void)storage_frontend_mount(disk_slot, storage_disk_ii_id, 1,
                                 disk2.c_str(), false);
  }
}

auto app_controller_initialize(AppConfig* config) -> int {
  if (config == nullptr) {
    return -1;
  }

  if (initialized) {
    app_controller_shutdown();
  }

  app_env_resolve_paths(config);

  linapple_set_machine_type(config->apple2_type);

  if (!load_custom_rom(config->rom_path.data())) {
    return -1;
  }

  // Made before the cards are placed, and on every restart, since a request
  // lasts one registration.
  if (first_harddisk_from_args(*config) >= 0) {
    linapple_request_card_for_run(harddisk_card_id);
  }

  if (linapple_init() != 0) {
    linapple_set_custom_rom(nullptr, 0);
    return -1;
  }
  initialized = true;

  // Reported here so every frontend and a headless machine start from the
  // configured plug; an SDL frontend reports again with the devices it opened.
  linapple_set_game_pulldowns(joystick_config_pulldown_mask());
  linapple_set_shift_key_mod(joystick_config_shift_key_mod());

  apply_screen_factor();

  if (config->is_pal) {
    linapple_video_set_mode(linapple_video_color_tvemu);
    linapple_video_set_standard(linapple_video_standard_pal);
  } else {
    linapple_video_set_mode(linapple_video_color_standard);
    linapple_video_set_standard(linapple_video_standard_ntsc);
  }

  const int config_speed =
      frontend_config::get_int("Configuration", "Emulation Speed",
                               static_cast<int>(emulation_speed_normal));
  if (config_speed >= 0 &&
      static_cast<uint32_t>(config_speed) <= emulation_speed_max) {
    linapple_set_speed(static_cast<uint32_t>(config_speed));
  }

  if (config->snapshot_path.at(0) != '\0') {
    save_state_set_filename(config->snapshot_path.data());
  }
  save_state_startup();

  initialize_directory(frontend_config::key_pref_start_dir,
                       frontend_state.current_dir.data(),
                       sizeof(frontend_state.current_dir));
  initialize_directory(frontend_config::key_pref_hdd_start_dir,
                       frontend_state.hdd_dir.data(),
                       sizeof(frontend_state.hdd_dir));
  initialize_directory(frontend_config::key_pref_savestate_dir,
                       frontend_state.save_state_dir.data(),
                       sizeof(frontend_state.save_state_dir));
  initialize_directory(frontend_config::key_ftp_local_dir,
                       frontend_state.ftp_local_dir.data(),
                       sizeof(frontend_state.ftp_local_dir));

  install_host_sink();

  std::string ftp_server = frontend_config::get_string(
      "Preferences", frontend_config::key_ftp_dir,
      "ftp://ftp.apple.asimov.net/pub/apple_II/images/games/");
  if (ftp_server.empty()) {
    ftp_server = "ftp://ftp.apple.asimov.net/pub/apple_II/images/games/";
  }
  util_safe_strcpy(frontend_state.ftp_server.data(), ftp_server.c_str(),
                   frontend_state.ftp_server.size());

  std::string ftp_server_hdd = frontend_config::get_string(
      "Preferences", frontend_config::key_ftp_hdd_dir,
      "ftp://ftp.apple.asimov.net/pub/apple_II/images/");
  if (ftp_server_hdd.empty()) {
    ftp_server_hdd = "ftp://ftp.apple.asimov.net/pub/apple_II/images/";
  }
  util_safe_strcpy(frontend_state.ftp_server_hdd.data(), ftp_server_hdd.c_str(),
                   frontend_state.ftp_server_hdd.size());

  std::string ftp_userpass = frontend_config::get_string(
      "Preferences", frontend_config::key_ftp_userpass,
      "anonymous:my-mail@mail.com");
  if (ftp_userpass.empty()) {
    ftp_userpass = "anonymous:my-mail@mail.com";
  }
  util_safe_strcpy(frontend_state.ftp_user_pass.data(), ftp_userpass.c_str(),
                   frontend_state.ftp_user_pass.size());

  frontend_update_keyboard_mapping();
  if (config->caps_lock_mode >= 0) {
    keyboard_set_caps_mode(config->caps_lock_mode);
  }

  linapple_set_mode(app_mode_running);
  frontend_state.restart = false;
  frontend_state.fullscreen = config->is_fullscreen;
  linapple_debug_set_enabled(!config->disable_debugger);

  harddisk_frontend_initialize();

  std::string sync_file = config->basic_sync_file.data();
  int line_mode = config->basic_line_mode < 0 ? 0 : config->basic_line_mode;
  if (!sync_file.empty()) {
    linapple_basic_sync_init(sync_file.c_str(),
                             line_mode == 1 ? linapple_basic_line_positional
                                            : linapple_basic_line_explicit);
  }

  if (config->control_socket_path.at(0) != '\0' &&
      !control_socket_init(config->control_socket_path.data())) {
    fprintf(stderr, "error: Could not open control socket '%s'\n",
            config->control_socket_path.data());
    app_controller_shutdown();
    return 1;
  }

  autoload_startup_disks(config);

  return 0;
}

auto app_controller_handle_diagnostic_commands(const AppConfig* config)
    -> bool {
  if (config == nullptr) {
    return false;
  }

  if (config->intent == INTENT_HELP) {
    app_args_print_help();
    return true;
  }

  if (config->intent != INTENT_DIAGNOSTIC) {
    return false;
  }

  if (config->is_list_hardware) {
    const size_t count = linapple_peripheral_count();
    auto print_group = [&](bool want_plugin, const char* header,
                           const char* underline) -> void {
      bool printed_header = false;
      for (size_t idx = 0; idx < count; ++idx) {
        LinapplePeripheralInfo card{};
        if (linapple_peripheral_get_info(idx, &card) != linapple_ok ||
            (card.is_plugin != 0) != want_plugin) {
          continue;
        }
        if (!printed_header) {
          printf("%s\n%s\n", header, underline);
          printed_header = true;
        }
        printf("- %-24s [%s] v%s\n", card.name, card.id, card.version);
        if (want_plugin && card.plugin_path[0] != '\0') {
          printf("  Path:   %s\n", card.plugin_path);
        }
        printf("  Author: %s\n", card.author);
        printf("  Desc:   %s\n", card.description);
        printf("  Slots:  ");
        bool first = true;
        for (int i = 0; i < slot_count; ++i) {
          if ((card.compatible_slots & (1U << static_cast<uint32_t>(i))) !=
              0U) {
            if (!first) {
              printf(", ");
            }
            printf("%d", i);
            first = false;
          }
        }
        printf("\n\n");
      }
    };
    print_group(false, "Built-in Peripherals:", "---------------------");
    print_group(true, "Dynamically Loaded Peripherals:",
                "-------------------------------");
    return true;
  }

  if (config->hardware_info_name.at(0) != '\0') {
    LinapplePeripheralInfo card{};
    if (linapple_peripheral_find_info(config->hardware_info_name.data(),
                                      &card) != linapple_ok) {
      fprintf(stderr, "error: Unknown hardware '%s'\n",
              config->hardware_info_name.data());
      return true;
    }

    printf("Hardware info: %s\n", card.name);
    printf("ABI Version: %d\n", card.abi_version);
    printf("Compatible Slots: ");
    bool first = true;
    for (int i = 0; i < slot_count; ++i) {
      if ((card.compatible_slots & (1U << static_cast<uint32_t>(i))) == 0) {
        continue;
      }
      if (!first) {
        printf(", ");
      }
      printf("%d", i);
      first = false;
    }
    printf("\n");
    if (card.is_plugin != 0 && card.plugin_path[0] != '\0') {
      printf("Plugin Path: %s\n", card.plugin_path);
    }
    return true;
  }

  if (config->test_cpu_file.at(0) != '\0') {
    linapple_cpu_test(config->test_cpu_file.data(), config->test_cpu_trap);
    return true;
  }

  return false;
}

static auto load_initial_disk(int drive, const char* path) -> void {
  if (path == nullptr || *path == '\0') {
    return;
  }

  std::string actual_path = path;
  if (access(actual_path.c_str(), R_OK) != 0) {
    size_t pos = actual_path.find_last_of('/');
    std::string filename =
        (pos != std::string::npos) ? actual_path.substr(pos + 1) : actual_path;
    std::string found = Path::find_data_file(filename);
    if (!found.empty()) {
      actual_path = found;
    }
  }

  int res = linapple_load_program(actual_path.c_str());
  if (res != linapple_program_not_a_program) {
    return;
  }

  if (storage_frontend_mount(storage_frontend_disk_slot(), storage_disk_ii_id,
                             static_cast<uint8_t>(drive), actual_path.c_str(),
                             false) == linapple_storage_err_none) {
    app_controller_save_disk_config(drive);
  }
}

// Both drives belong to the one card, so a missing card is reported once
// whichever drives were named. Only the command line installs a card for the
// run, so a saved image with no card to go into stays unmounted. An error
// reaches the terminal through the log, so it is logged once and not printed.
static auto load_initial_harddisks(const AppConfig& config) -> void {
  int first_named = -1;
  for (size_t i = 0; i < config.harddisk_path.size(); ++i) {
    if (config.harddisk_path.at(i).at(0) != '\0') {
      first_named = static_cast<int>(i);
      break;
    }
  }
  if (first_named < 0) {
    return;
  }

  if (linapple_peripheral_slot_of(harddisk_card_id) < 0) {
    const int from_args = first_harddisk_from_args(config);
    if (from_args < 0) {
      frontend_log::warning(
          "Harddisk Image %d is set but no hard disk is configured; not "
          "mounted\n",
          first_named + 1);
      return;
    }
    LinapplePeripheralInfo hd_info{};
    const bool has_hd_card = linapple_peripheral_find_info(
                                 harddisk_card_id, &hd_info) == linapple_ok;
    frontend_log::error("--hd%d: %s; image not mounted\n", from_args + 1,
                        !has_hd_card ? "this build has no Harddisk card"
                                     : "no free slot for the Harddisk");
    return;
  }

  for (size_t i = 0; i < config.harddisk_path.size(); ++i) {
    const char* path = config.harddisk_path.at(i).data();
    if (*path == '\0') {
      continue;
    }
    if (config.harddisk_path_from_args.at(i)) {
      harddisk_frontend_insert_for_run(static_cast<int>(i), path);
    } else {
      harddisk_frontend_insert(static_cast<int>(i), path, false);
    }
  }
}

auto app_controller_load_initial_media(const AppConfig* config) -> void {
  if (config == nullptr) {
    return;
  }

  for (size_t i = 0; i < frontend_disk_drive_count; ++i) {
    const char* path = config->disk_path.at(i).data();
    load_initial_disk(static_cast<int>(i), path);
  }

  if ((config->program_path.at(0) != '\0') &&
      (linapple_load_program(config->program_path.data()) != 0)) {
    fprintf(stderr, "error: Could not load program '%s'\n",
            config->program_path.data());
  }

  load_initial_harddisks(*config);

  // Not linapple_reset_hard: that clears the RAM a --load program sits in.
  if (config->is_boot) {
    linapple_reset_soft();
    linapple_peripheral_reset_all();
    linapple_video_redraw();
  }
}

auto app_controller_shutdown() -> void {
  linapple_set_custom_rom(nullptr, 0);
  if (!initialized) {
    return;
  }

  control_socket_shutdown();
  linapple_basic_sync_shutdown();
  save_state_shutdown();
  linapple_shutdown();
  linapple_log_destroy();

  initialized = false;
}

auto app_controller_save_disk_config(int drive) -> void {
  if (drive != 0 && drive != 1) {
    return;
  }

  LinappleStorageUnitStatus status{};
  if (!storage_frontend_query_unit(storage_frontend_disk_slot(),
                                   storage_disk_ii_id,
                                   static_cast<uint8_t>(drive), &status)) {
    return;
  }

  frontend_config::set_string("Slots",
                              (drive == 0) ? frontend_config::key_disk_image1
                                           : frontend_config::key_disk_image2,
                              status.full_path);
}

auto app_controller_save_harddisk_config(int drive) -> void {
  if (drive != 0 && drive != 1) {
    return;
  }

  LinappleStorageUnitStatus status{};
  if (!storage_frontend_query_unit(harddisk_frontend_slot(),
                                   storage_harddisk_id,
                                   static_cast<uint8_t>(drive), &status)) {
    return;
  }

  // set_string keeps the harddisk_path field in step with the key, so what
  // the next save writes is what the drive holds.
  frontend_config::set_string(frontend_config::sec_preferences,
                              (drive == 0) ? frontend_config::key_hdd_image1
                                           : frontend_config::key_hdd_image2,
                              status.full_path);
}

auto app_controller_should_restart() -> bool { return frontend_state.restart; }

auto app_controller_set_restart(bool restart) -> void {
  frontend_state.restart = restart;
}
