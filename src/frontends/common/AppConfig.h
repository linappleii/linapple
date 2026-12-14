// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/LinAppleCore.h"
#include "frontends/common/FrontendConfig.h"

enum AppIntent : uint8_t {
  INTENT_RUN,
  INTENT_DIAGNOSTIC,
  INTENT_HELP,
  INTENT_ERROR,
};

constexpr size_t frontend_argv_extra_max = 64;
constexpr size_t frontend_disk_drive_count = 2;
constexpr uint16_t frontend_default_cpu_trap = 0x336D;

struct AppConfig {
  AppIntent intent = INTENT_RUN;
  std::array<std::array<char, frontend_config::path_max>,
             frontend_disk_drive_count>
      disk_path = {};
  std::array<std::array<char, frontend_config::path_max>, 2> harddisk_path = {};
  std::array<bool, 2> harddisk_path_from_args = {};
  std::array<char, frontend_config::path_max> program_path = {};
  std::array<char, frontend_config::path_max> config_path = {};
  std::array<char, frontend_config::path_max> snapshot_path = {};
  std::array<char, frontend_config::path_max> audio_dump_path = {};
  std::array<char, frontend_config::path_max> rom_path = {};

  int32_t apple2_type = linapple_machine_apple2e_enhanced;
  bool apple2_type_explicit = false;
  bool is_pal = false;
  bool is_pal_explicit = false;
  bool is_fullscreen = false;
  bool is_fullscreen_explicit = false;
  bool is_boot = false;
  bool is_benchmark = false;
  bool is_log = false;
  bool is_verbose = false;
  int caps_lock_mode = -1;

  bool is_list_hardware = false;
  std::array<char, frontend_config::path_max> hardware_info_name = {};

  std::array<char, frontend_config::path_max> test_cpu_file = {};
  uint16_t test_cpu_trap = frontend_default_cpu_trap;
  std::array<char, frontend_config::path_max> debugger_script = {};
  bool disable_debugger = false;

  std::array<char, frontend_config::path_max> basic_sync_file = {};
  int basic_line_mode = -1;

  int tui_render_mode = 0;
  bool tui_render_mode_explicit = false;

  int argc_extra = 0;
  std::array<const char*, frontend_argv_extra_max> argv_extra = {};
};

inline auto app_config_default(AppConfig* config) -> void {
  if (config == nullptr) {
    return;
  }
  *config = AppConfig{};
}
