// SPDX-License-Identifier: GPL-2.0-only
#include "HeadlessHarness.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "apple2/Memory.h"
#include "apple2/Video.h"
#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/Peripheral_Audio.h"
#include "apple2/peripherals/disk/DiskCommands.h"
#include "core/CoreState.h"
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Types.h"
#include "core/Registry.h"
#include "core/Util_Crc32.h"
#include "core/Util_Text.h"
#include "doctest.h"
#include "frontends/common/AppArgs.h"
#include "frontends/common/AppConfig.h"
#include "frontends/common/AppController.h"
#include "frontends/common/AppEnvironment.h"
#include "test_fixtures.h"

namespace {

auto on_audio_channels(void* ctx, const char* peripheral_id, int slot,
                       const float* const* channels, size_t num_channels,
                       size_t num_samples) -> void {
  (void)peripheral_id;
  (void)slot;
  (void)channels;
  (void)num_channels;
  static_cast<HeadlessHarness*>(ctx)->handle_audio(nullptr, num_samples);
}

auto on_audio_source_register(void* ctx, int slot, const char* peripheral_id,
                              const PeripheralAudioInfo* info) -> void {
  (void)ctx;
  (void)slot;
  (void)peripheral_id;
  (void)info;
}

auto on_audio_source_unregister(void* ctx, int slot, const char* peripheral_id)
    -> void {
  (void)ctx;
  (void)slot;
  (void)peripheral_id;
}

auto on_video_frame(void* ctx, const LinappleFrameView* frame) -> void {
  (void)frame;
  ++static_cast<HeadlessHarness*>(ctx)->total_video_frames;
}

}  // namespace

HeadlessHarness::HeadlessHarness(
    const TestFixtures::ScopedTestConfig& test_config) {
  AppConfig config = {};
  app_config_default(&config);
  start(test_config, &config);
}

HeadlessHarness::HeadlessHarness(
    const TestFixtures::ScopedTestConfig& test_config, int argc,
    char** argv) {
  // Parsed into the one configuration object, as every frontend's main does,
  // so the controller reads its paths from the instance's own buffers.
  AppConfig& config = Configuration::instance();
  app_config_default(&config);
  REQUIRE(app_args_parse(argc, argv, &config) == 0);
  start(test_config, &config);
  app_controller_load_initial_media(&config);
}

auto HeadlessHarness::start(const TestFixtures::ScopedTestConfig& test_config,
                            AppConfig* config) -> void {
  util_safe_strcpy(config->config_path.data(), test_config.c_str(),
                   path_max_len);
  app_env_resolve_paths(config);

  app_controller_initialize(config);

  video_set_rendering_enabled(false);
  register_callbacks(false);

  is_initialized = true;
}

HeadlessHarness::~HeadlessHarness() {
  if (is_initialized) {
    video_set_rendering_enabled(true);
    linapple_register_frontend_callbacks(nullptr);
    app_controller_shutdown();
    is_initialized = false;
  }
}

auto HeadlessHarness::register_callbacks(bool with_video) -> void {
  LinappleFrontendCallbacks callbacks{};
  callbacks.abi_version = linapple_frontend_abi_version;
  callbacks.struct_size = sizeof(callbacks);
  callbacks.capabilities = linapple_frontend_cap_audio;
  callbacks.ctx = this;
  callbacks.on_audio_channels = on_audio_channels;
  callbacks.on_audio_source_register = on_audio_source_register;
  callbacks.on_audio_source_unregister = on_audio_source_unregister;
  if (with_video) {
    callbacks.capabilities |= linapple_frontend_cap_video;
    callbacks.on_video_frame = on_video_frame;
  }
  REQUIRE(linapple_register_frontend_callbacks(&callbacks) == linapple_ok);
}

auto HeadlessHarness::count_video_frames(bool enabled) -> void {
  if (enabled) {
    total_video_frames = 0;
  }
  register_callbacks(enabled);
}

auto HeadlessHarness::mount_disk(int slot, int drive, const std::string& path)
    -> void {
  const char* reg_key = (drive == 0) ? cfg_disk_image1 : cfg_disk_image2;
  Configuration::instance().set_string("Slots", reg_key, path);

  DiskInsertCmd cmd{};
  cmd.drive = (drive == 0) ? disk_drive_0 : disk_drive_1;
  util_safe_strcpy(cmd.path, path.c_str(), disk_insert_path_max);
  cmd.write_protected = 0;
  peripheral_command(slot, disk_cmd_insert, &cmd, sizeof(cmd));
  peripheral_manager_think(100);
}

auto HeadlessHarness::boot() -> void {
  linapple_reset_hard();
  system_state.mode = app_mode_running;
}

auto HeadlessHarness::reset_soft() -> void {
  linapple_reset_soft();
  system_state.mode = app_mode_running;
}

auto HeadlessHarness::run_frames(uint32_t count) -> void {
  constexpr int apple2_frame_cycles = 17030;
  for (uint32_t i = 0; i < count; ++i) {
    linapple_run_frame(apple2_frame_cycles);
  }
}

auto HeadlessHarness::type_string(const std::string& text,
                                    uint32_t frames_per_stroke) -> void {
  // Without the card the case would fail downstream for no visible reason.
  REQUIRE(peripheral_present(0, "linapple.keyboard"));
  // While a drive spins one frame here is a hundred in the machine, and a key
  // held a hundred frames repeats on a //e, so strokes are counted in the
  // machine's frames.
  const bool disk_turbo = linapple_set_disk_turbo(false);
  for (char c : text) {
    uint8_t key = static_cast<uint8_t>(c);
    if (c == '\n' || c == '\r') {
      key = linapple_key_return;
    }
    linapple_set_key_state(key, true);
    run_frames(frames_per_stroke);
    linapple_set_key_state(key, false);
    run_frames(frames_per_stroke);
  }
  linapple_set_disk_turbo(disk_turbo);
}

auto HeadlessHarness::get_frame_crc32() -> uint32_t {
  video_redraw_screen();
  const uint32_t* pixels = video_get_output_buffer();
  if (pixels == nullptr) {
    return 0;
  }
  const size_t pixel_count = static_cast<size_t>(560) * 384;
  return crc32_compute(pixels, pixel_count * sizeof(uint32_t));
}

auto HeadlessHarness::get_text_row(int row, bool trim_trailing)
    -> std::string {
  if (row < 0 || row >= 24 || mem == nullptr) {
    return "";
  }
  static const std::array<uint16_t, 24> row_offsets = {
      0x000, 0x080, 0x100, 0x180, 0x200, 0x280, 0x300, 0x380,
      0x028, 0x0A8, 0x128, 0x1A8, 0x228, 0x2A8, 0x328, 0x3A8,
      0x050, 0x0D0, 0x150, 0x1D0, 0x250, 0x2D0, 0x350, 0x3D0,
  };

  std::string row_str;
  row_str.reserve(40);
  for (int col = 0; col < 40; ++col) {
    uint16_t addr = 0x0400 + row_offsets.at(static_cast<size_t>(row)) +
                    static_cast<uint16_t>(col);
    uint8_t code = mem[addr];
    char ch = static_cast<char>(code & 0x7F);
    if (ch < 0x20) {
      ch = (ch == 0) ? '@' : static_cast<char>('A' + ch - 1);
    }
    row_str.push_back(ch);
  }
  if (trim_trailing) {
    while (!row_str.empty() &&
           (row_str.back() == ' ' ||
            static_cast<unsigned char>(row_str.back()) == 0x7F)) {
      row_str.pop_back();
    }
  }
  return row_str;
}

auto HeadlessHarness::get_audio_sample_count() const -> size_t {
  return total_audio_samples;
}

auto HeadlessHarness::get_video_frame_count() const -> size_t {
  return total_video_frames;
}

auto HeadlessHarness::assert_screen_matches(uint32_t golden_crc) -> void {
  CHECK(get_frame_crc32() == golden_crc);
}

auto HeadlessHarness::handle_audio(const int16_t* samples, size_t num_samples)
    -> void {
  (void)samples;
  total_audio_samples += num_samples;
}
