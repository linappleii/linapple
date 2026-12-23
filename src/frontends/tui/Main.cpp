// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <thread>

#include "TuiAudio.h"
#include "TuiInput.h"
#include "TuiTerminal.h"
#include "TuiVideo.h"
#include "common/AppArgs.h"
#include "common/AppConfig.h"
#include "common/AppController.h"
#include "common/AudioMixer.h"
#include "common/ControlSocket.h"
#include "common/FramePacer.h"
#include "common/MouseFrontend.h"
#include "linapple/LinAppleCore.h"

namespace {

auto on_video_frame(void* ctx, const LinappleFrameView* frame) -> void {
  (void)ctx;
  tui_video_render_frame(frame->pixels, frame->width, frame->height,
                         frame->pitch_bytes);
}

auto on_title_changed(void* ctx, const char* title) -> void {
  (void)ctx;
  if (*title != '\0') {
    std::printf("\x1b]0;%s\x07", title);
    std::fflush(stdout);
  }
}

auto register_frontend_callbacks() -> void {
  LinappleFrontendCallbacks callbacks{};
  callbacks.abi_version = linapple_frontend_abi_version;
  callbacks.struct_size = sizeof(callbacks);
  callbacks.capabilities =
      linapple_frontend_cap_video | linapple_frontend_cap_title;
  callbacks.on_video_frame = on_video_frame;
  callbacks.on_title_changed = on_title_changed;
  audio_mixer_bind_frontend_callbacks(&callbacks);
  if (linapple_register_frontend_callbacks(&callbacks) != linapple_ok) {
    std::fprintf(stderr, "Could not register the frontend callbacks\n");
  }
}

}  // namespace

auto main(int argc, char** argv) -> int {
  AppConfig config{};
  if (app_args_parse(argc, argv, &config) != 0) {
    return 1;
  }

  if (app_controller_handle_diagnostic_commands(&config)) {
    return 0;
  }

  if (tui_terminal_initialize() != 0) {
    return 1;
  }

  do {
    app_controller_set_restart(false);

    if (app_controller_initialize(&config) != 0) {
      tui_terminal_shutdown();
      return 1;
    }

    mouse_frontend_initialize();
    tui_video_initialize();
    tui_video_set_render_mode(config.tui_render_mode == 1 ? tui_render_block
                                                          : tui_render_smart);
    tui_input_initialize();
    // tui_audio_initialize owns the mixer's rate: it is the only code here
    // that knows what rate the device was actually configured at.
    tui_audio_initialize();

    register_frontend_callbacks();

    app_controller_load_initial_media(&config);

    FramePacer pacer;

    while (!tui_terminal_is_interrupted() && !app_controller_should_restart() &&
           linapple_get_mode() != app_mode_exit) {
      if (tui_terminal_was_resized()) {
        tui_terminal_clear_resized();
        tui_video_on_resize();
        tui_input_on_resize();
        if (linapple_get_mode() == app_mode_paused) {
          tui_video_render_frame(nullptr, 0, 0, 0);
        }
      }

      tui_input_poll();

      if (linapple_get_mode() == app_mode_debug) {
        tui_video_render_frame(nullptr, 0, 0, 0);
      } else {
        uint32_t cycles = linapple_get_frame_cycles();
        linapple_run_frame(cycles);
      }
      control_socket_tick();

      if (!linapple_get_turbo()) {
        pacer.wait_for_next_frame();
      } else {
        pacer.resync();
        std::this_thread::yield();
      }
    }

    linapple_register_frontend_callbacks(nullptr);

    tui_audio_shutdown();
    tui_video_shutdown();
    tui_input_shutdown();

    app_controller_shutdown();
  } while (app_controller_should_restart() && !tui_terminal_is_interrupted() &&
           linapple_get_mode() != app_mode_exit);

  tui_terminal_shutdown();

  return 0;
}
