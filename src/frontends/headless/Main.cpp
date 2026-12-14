// SPDX-License-Identifier: GPL-2.0-only
#include <cstddef>
#include <iostream>

#include "apple2/peripherals/Peripheral_Audio.h"
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Types.h"
#include "core/Registry.h"
#include "frontends/common/AppArgs.h"
#include "frontends/common/AppController.h"

namespace {

auto on_video_frame(void* /*ctx*/, const LinappleFrameView* /*frame*/) -> void {
}

auto on_audio_channels(void* /*ctx*/, const char* /*peripheral_id*/,
                       int /*slot*/, const float* const* /*channels*/,
                       size_t /*num_channels*/, size_t /*num_samples*/)
    -> void {}

auto on_audio_source_register(void* /*ctx*/, int /*slot*/,
                              const char* /*peripheral_id*/,
                              const PeripheralAudioInfo* /*info*/) -> void {}

auto on_audio_source_unregister(void* /*ctx*/, int /*slot*/,
                                const char* /*peripheral_id*/) -> void {}

auto on_title_changed(void* /*ctx*/, const char* /*title*/) -> void {}

}  // namespace

auto main(int argc, char** argv) -> int {
  AppConfig& config = Configuration::instance();
  if (app_args_parse(argc, argv, &config) != 0) {
    return 1;
  }

  if (app_controller_handle_diagnostic_commands(&config)) {
    return 0;
  }

  if (app_controller_initialize(&config) != 0) {
    return 1;
  }

  std::cout << "Starting LinApple Headless Frontend…" << std::endl;

  LinappleFrontendCallbacks callbacks{};
  callbacks.abi_version = linapple_frontend_abi_version;
  callbacks.struct_size = sizeof(callbacks);
  callbacks.capabilities = linapple_frontend_cap_video |
                           linapple_frontend_cap_audio |
                           linapple_frontend_cap_title;
  callbacks.on_video_frame = on_video_frame;
  callbacks.on_audio_channels = on_audio_channels;
  callbacks.on_audio_source_register = on_audio_source_register;
  callbacks.on_audio_source_unregister = on_audio_source_unregister;
  callbacks.on_title_changed = on_title_changed;
  if (linapple_register_frontend_callbacks(&callbacks) != linapple_ok) {
    app_controller_shutdown();
    return 1;
  }

  app_controller_load_initial_media(&config);

  constexpr int headless_frames = 60;
  constexpr int apple2_frame_cycles = 17030;

  for (int i = 0; i < headless_frames && linapple_get_mode() != app_mode_exit;
       ++i) {
    linapple_run_frame(apple2_frame_cycles);
  }

  linapple_register_frontend_callbacks(nullptr);
  app_controller_shutdown();

  std::cout << "Headless execution complete." << std::endl;

  return 0;
}
