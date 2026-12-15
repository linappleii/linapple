// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "linapple/LinAppleCore.h"

namespace frontend_config {

constexpr size_t path_max = 260;

constexpr const char* sec_configuration = "Configuration";
constexpr const char* sec_slots = "Slots";
constexpr const char* sec_preferences = "Preferences";

constexpr const char* key_computer_emulation = "Computer Emulation";
constexpr const char* key_apple2_type = "Apple2 Type";
constexpr const char* key_spkr_volume = "Speaker Volume";
constexpr const char* key_mb_volume = "Mockingboard Volume";
constexpr const char* key_soundcard_type = "Soundcard Type";
constexpr const char* key_keyb_type = "Keyboard Type";
constexpr const char* key_keyb_charset_switch = "Keyboard Rocker Switch";
constexpr const char* key_savestate_filename = "Save State Filename";
constexpr const char* key_save_state_on_exit = "Save State On Exit";
constexpr const char* key_hdd_enabled = "Harddisk Enable";
constexpr const char* key_hdd_image1 = "Harddisk Image 1";
constexpr const char* key_hdd_image2 = "Harddisk Image 2";
constexpr const char* key_disk_image1 = "Disk Image 1";
constexpr const char* key_disk_image2 = "Disk Image 2";
constexpr const char* key_slot6_autoload = "Slot 6 Autoload";

constexpr const char* key_joy_type1 = "Joystick 0";
constexpr const char* key_joy_type2 = "Joystick 1";
constexpr const char* key_joy_index1 = "Joystick 0 Index";
constexpr const char* key_joy_index2 = "Joystick 1 Index";
constexpr const char* key_joy_button1_1 = "Joystick 0 Button 1";
constexpr const char* key_joy_button1_2 = "Joystick 0 Button 2";
constexpr const char* key_joy_button2_1 = "Joystick 1 Button 1";
constexpr const char* key_joy_axis1_0 = "Joystick 0 Axis 0";
constexpr const char* key_joy_axis1_1 = "Joystick 0 Axis 1";
constexpr const char* key_joy_axis2_0 = "Joystick 1 Axis 0";
constexpr const char* key_joy_axis2_1 = "Joystick 1 Axis 1";

constexpr const char* key_pprinter_filename = "Parallel Printer Filename";
constexpr const char* key_printer_append = "Append to printer file";
constexpr const char* key_printer_eight_bit = "Printer 8-bit output";
constexpr const char* key_serial_port = "Serial Port";
constexpr const char* key_serial_switches_1 = "Serial Switches 1";
constexpr const char* key_serial_switches_2 = "Serial Switches 2";

constexpr const char* key_pdl_xtrim = "PDL X-Trim";
constexpr const char* key_pdl_ytrim = "PDL Y-Trim";
constexpr const char* key_shift_key_mod = "Shift-key mod";
constexpr const char* key_scrolllock_toggle = "ScrollLock Toggle";
constexpr const char* key_mouse_in_slot4 = "Mouse in slot 4";
constexpr const char* key_mouse_capture = "Mouse Capture";
constexpr const char* key_basic_sync_file = "Basic Live Sync File";
constexpr const char* key_basic_line_mode = "Basic Line Numbering";

constexpr const char* key_pref_start_dir = "Slot 6 Directory";
constexpr const char* key_pref_hdd_start_dir = "HDV Starting Directory";
constexpr const char* key_pref_savestate_dir = "Save State Directory";

constexpr const char* key_show_leds = "Show Leds";
constexpr const char* key_disable_debugger = "Disable Debugger";
constexpr const char* key_tui_render_mode = "TUI Render Mode";

constexpr const char* key_ftp_dir = "FTP Server";
constexpr const char* key_ftp_hdd_dir = "FTP ServerHDD";
constexpr const char* key_ftp_local_dir = "FTP Local Dir";
constexpr const char* key_ftp_userpass = "FTP UserPass";

inline auto load(const std::string& path) -> bool {
  return linapple_config_load(path.c_str()) == linapple_ok;
}

inline auto save() -> bool { return linapple_config_save() == linapple_ok; }

inline auto set_path(const std::string& path) -> bool {
  return linapple_config_set_path(path.c_str()) == linapple_ok;
}

inline auto get_path() -> std::string {
  size_t required = 0;
  const LinappleStringBuf probe{nullptr, 0};
  const LinappleStatus st = linapple_config_get_path(probe, &required);
  if (st != linapple_err_buffer_too_small || required == 0) {
    return "";
  }
  std::vector<char> buf(required, '\0');
  const LinappleStringBuf out{buf.data(), buf.size()};
  if (linapple_config_get_path(out, &required) != linapple_ok) {
    return "";
  }
  return {buf.data()};
}

inline auto load_string(const char* section, const char* key, std::string* out)
    -> bool {
  if (out == nullptr) {
    return false;
  }
  size_t required = 0;
  const LinappleStringBuf probe{nullptr, 0};
  const LinappleStatus st =
      linapple_config_get_string(section, key, probe, &required);
  if (st != linapple_err_buffer_too_small || required == 0) {
    return false;
  }
  std::vector<char> buf(required, '\0');
  const LinappleStringBuf dst{buf.data(), buf.size()};
  if (linapple_config_get_string(section, key, dst, &required) != linapple_ok) {
    return false;
  }
  *out = buf.data();
  return true;
}

inline auto get_string(const char* section, const char* key,
                       const std::string& default_value = "") -> std::string {
  std::string out;
  return load_string(section, key, &out) ? out : default_value;
}

inline auto set_string(const char* section, const char* key, const char* value)
    -> void {
  (void)linapple_config_set_string(section, key, value);
}

inline auto set_string(const char* section, const char* key,
                       const std::string& value) -> void {
  (void)linapple_config_set_string(section, key, value.c_str());
}

inline auto load_int(const char* section, const char* key, uint32_t* out)
    -> bool {
  if (out == nullptr) {
    return false;
  }
  int32_t val = 0;
  if (linapple_config_get_int(section, key, &val) != linapple_ok) {
    return false;
  }
  *out = static_cast<uint32_t>(val);
  return true;
}

inline auto get_int(const char* section, const char* key,
                    uint32_t default_value = 0) -> uint32_t {
  uint32_t out = 0;
  return load_int(section, key, &out) ? out : default_value;
}

inline auto set_int(const char* section, const char* key, int value) -> void {
  (void)linapple_config_set_int(section, key, static_cast<int32_t>(value));
}

inline auto load_bool(const char* section, const char* key, bool* out) -> bool {
  return linapple_config_get_bool(section, key, out) == linapple_ok;
}

inline auto set_bool(const char* section, const char* key, bool value) -> void {
  (void)linapple_config_set_bool(section, key, value);
}

inline auto get_section(const char* section)
    -> std::map<std::string, std::string> {
  std::map<std::string, std::string> result;
  auto collector = [](void* ctx, const char* key, const char* value) -> void {
    auto* map = static_cast<std::map<std::string, std::string>*>(ctx);
    (*map)[key] = value;
  };
  (void)linapple_config_enum_section(section, collector, &result);
  return result;
}

}  // namespace frontend_config
