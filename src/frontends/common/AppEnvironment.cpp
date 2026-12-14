// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/common/AppEnvironment.h"

#include <cstdint>
#include <exception>
#include <string>
#include <vector>

#include "core/LinAppleCore.h"
#include "core/Util_Path.h"
#include "core/Util_Text.h"
#include "frontends/common/AppConfig.h"
#include "frontends/common/FrontendConfig.h"

namespace {

constexpr const char* config_file_name = "linapple.conf";

auto sync_app_config_from_abi(AppConfig* config) -> void {
  using namespace frontend_config;
  if (!config->apple2_type_explicit) {
    std::string emul_str = get_string(sec_configuration, key_computer_emulation);
    if (emul_str.empty()) {
      emul_str = get_string(sec_preferences, key_computer_emulation);
    }
    if (!emul_str.empty()) {
      try {
        const uint32_t emul = std::stoul(emul_str, nullptr, 0);
        switch (emul) {
          case 0:
            config->apple2_type = linapple_machine_apple2;
            break;
          case 1:
            config->apple2_type = linapple_machine_apple2_plus;
            break;
          case 2:
            config->apple2_type = linapple_machine_apple2e;
            break;
          case 3:
          default:
            config->apple2_type = linapple_machine_apple2e_enhanced;
            break;
        }
      } catch (const std::exception&) {
        config->apple2_type = linapple_machine_apple2e_enhanced;
      }
    }
  }

  if (!config->is_fullscreen_explicit) {
    const std::string fs_str = get_string(sec_configuration, "Fullscreen");
    if (!fs_str.empty()) {
      config->is_fullscreen =
          (fs_str == "1" || fs_str == "true" || fs_str == "yes");
    }
  }

  if (!config->is_pal_explicit) {
    const std::string vid_str =
        get_string(sec_configuration, "Video Emulation");
    if (!vid_str.empty()) {
      try {
        config->is_pal = (std::stoul(vid_str, nullptr, 0) == 2);
      } catch (const std::exception&) {
        config->is_pal = false;
      }
    }
  }

  if (config->disk_path.at(0).at(0) == '\0') {
    std::string d1 = get_string(sec_slots, key_disk_image1);
    if (d1.empty()) {
      d1 = get_string(sec_configuration, key_disk_image1);
    }
    if (d1.empty()) {
      d1 = get_string(sec_preferences, key_disk_image1);
    }
    if (!d1.empty()) {
      util_safe_strcpy(config->disk_path.at(0).data(), d1.c_str(), path_max);
    }
  }
  if (config->disk_path.at(1).at(0) == '\0') {
    std::string d2 = get_string(sec_slots, key_disk_image2);
    if (d2.empty()) {
      d2 = get_string(sec_configuration, key_disk_image2);
    }
    if (d2.empty()) {
      d2 = get_string(sec_preferences, key_disk_image2);
    }
    if (!d2.empty()) {
      util_safe_strcpy(config->disk_path.at(1).data(), d2.c_str(), path_max);
    }
  }

  if (config->harddisk_path.at(0).at(0) == '\0') {
    std::string hd1 = get_string(sec_preferences, key_hdd_image1);
    if (hd1.empty()) {
      hd1 = get_string(sec_configuration, key_hdd_image1);
    }
    if (!hd1.empty()) {
      util_safe_strcpy(config->harddisk_path.at(0).data(), hd1.c_str(),
                       path_max);
    }
  }
  if (config->harddisk_path.at(1).at(0) == '\0') {
    std::string hd2 = get_string(sec_preferences, key_hdd_image2);
    if (hd2.empty()) {
      hd2 = get_string(sec_configuration, key_hdd_image2);
    }
    if (!hd2.empty()) {
      util_safe_strcpy(config->harddisk_path.at(1).data(), hd2.c_str(),
                       path_max);
    }
  }

  if (config->snapshot_path.at(0) == '\0') {
    const std::string snap =
        get_string(sec_configuration, key_savestate_filename);
    if (!snap.empty()) {
      util_safe_strcpy(config->snapshot_path.data(), snap.c_str(), path_max);
    }
  }

  if (config->basic_sync_file.at(0) == '\0') {
    const std::string sync_f =
        get_string(sec_configuration, key_basic_sync_file);
    if (!sync_f.empty()) {
      util_safe_strcpy(config->basic_sync_file.data(), sync_f.c_str(),
                       path_max);
    }
  }
  if (config->basic_line_mode < 0) {
    const std::string bmode_str =
        get_string(sec_configuration, key_basic_line_mode);
    if (!bmode_str.empty()) {
      try {
        config->basic_line_mode =
            static_cast<int>(std::stoul(bmode_str, nullptr, 0));
      } catch (const std::exception&) {
        config->basic_line_mode = 0;
      }
    }
  }

  if (!config->tui_render_mode_explicit) {
    const std::string rmode =
        get_string(sec_configuration, key_tui_render_mode);
    if (rmode == "block" || rmode == "simple") {
      config->tui_render_mode = 1;
    } else if (rmode == "smart" || rmode == "shape") {
      config->tui_render_mode = 0;
    }
  }

  const std::string dbg_str =
      get_string(sec_configuration, key_disable_debugger);
  if (!dbg_str.empty() &&
      (dbg_str == "1" || dbg_str == "true" || dbg_str == "yes")) {
    config->disable_debugger = true;
  }
}

}  // namespace

auto app_env_resolve_paths(AppConfig* config) -> void {
  if (config == nullptr) {
    return;
  }

  const std::string user_config_dir = Path::get_user_config_dir();
  std::vector<std::string> search_paths;

  if (config->config_path.at(0) != '\0') {
    search_paths.emplace_back(config->config_path.data());
  }

  search_paths.emplace_back(Path::join(user_config_dir, config_file_name));
  search_paths.emplace_back(config_file_name);
  search_paths.emplace_back(Path::find_data_file(config_file_name));

  std::string final_path;
  for (const auto& path : search_paths) {
    if (path.empty()) {
      continue;
    }
    if (frontend_config::load(path)) {
      final_path = path;
      break;
    }
  }

  if (final_path.empty()) {
    Path::ensure_dir_exists(user_config_dir);
    final_path = Path::join(user_config_dir, config_file_name);
    frontend_config::set_path(final_path);
    util_safe_strcpy(config->config_path.data(), final_path.c_str(),
                     frontend_config::path_max);
  } else {
    util_safe_strcpy(config->config_path.data(), final_path.c_str(),
                     frontend_config::path_max);
    sync_app_config_from_abi(config);
  }

  linapple_log_init();

  if (config->is_verbose) {
    linapple_log_set_verbosity(linapple_log_perf);
  } else if (config->is_log) {
    linapple_log_set_verbosity(linapple_log_info);
  } else {
    linapple_log_set_verbosity(linapple_log_warning);
  }
}
