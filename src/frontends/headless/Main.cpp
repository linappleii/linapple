// SPDX-License-Identifier: GPL-2.0-only
#include <cstddef>
#include <cstdint>
#include <iostream>

#include "common/AppArgs.h"
#include "common/AppConfig.h"
#include "common/AppController.h"
#include "common/ControlSocket.h"
#include "common/FramePacer.h"
#include "linapple/LinAppleCore.h"
#include "linapple/LinAppleCore_Audio.h"
#include "linapple/LinAppleCore_Types.h"

namespace {

auto on_video_frame(void* /*ctx*/, const LinappleFrameView* /*frame*/) -> void {
}

auto on_audio_channels(void* /*ctx*/, const char* /*peripheral_id*/,
                       int /*slot*/, const float* const* /*channels*/,
                       size_t /*num_channels*/, size_t /*num_samples*/)
    -> void {}

auto on_audio_source_register(void* /*ctx*/, int /*slot*/,
                              const char* /*peripheral_id*/,
                              const LinappleAudioInfo* /*info*/) -> void {}

auto on_audio_source_unregister(void* /*ctx*/, int /*slot*/,
                                const char* /*peripheral_id*/) -> void {}

auto on_title_changed(void* /*ctx*/, const char* /*title*/) -> void {}

}  // namespace

auto main(int argc, char** argv) -> int {
  AppConfig config{};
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

  if (control_socket_is_active()) {
    FramePacer pacer;
    while (linapple_get_mode() != app_mode_exit) {
      const uint32_t cycles = linapple_get_frame_cycles();
      linapple_run_frame(cycles);
      control_socket_tick();
      if (!linapple_get_turbo()) {
        pacer.wait_for_next_frame();
      } else {
        pacer.resync();
      }
    }
  } else {
    constexpr int headless_frames = 60;
    constexpr int apple2_frame_cycles = 17030;

    for (int i = 0; i < headless_frames && linapple_get_mode() != app_mode_exit;
         ++i) {
      linapple_run_frame(apple2_frame_cycles);
    }
  }

  linapple_register_frontend_callbacks(nullptr);
  app_controller_shutdown();

  std::cout << "Headless execution complete." << std::endl;

  return 0;
}
