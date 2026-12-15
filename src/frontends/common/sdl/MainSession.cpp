// SPDX-License-Identifier: GPL-2.0-only
#if ENABLE_FTP
#include <memory>
#include <new>

#include "frontends/common/ftp/FtpClient.h"
#endif

#include <cstdint>

#include "Frame.h"
#include "SdlBackend.h"
#include "core/LinAppleCore.h"
#include "core/LinAppleCore_Types.h"
#include "frontends/common/AppController.h"
#include "frontends/common/AudioMixer.h"
#include "frontends/common/Frontend.h"
#include "frontends/common/FrontendLog.h"
#include "frontends/common/MouseFrontend.h"
#include "frontends/common/sdl/JoystickFrontend.h"

using frontend_log::error;

#if ENABLE_FTP
static std::unique_ptr<CurlGlobalGuard> curl_guard;
#endif

auto single_step(bool is_reinit) -> void {
  (void)is_reinit;
  linapple_run_frame(1);
}

auto sys_init() -> int {
  if (init_sdl() != 0) {
    return 1;
  }

#if ENABLE_FTP
  curl_guard = std::unique_ptr<CurlGlobalGuard>(new (std::nothrow)
                                                        CurlGlobalGuard());
  if (!curl_guard) {
    error("Could not initialize CURL global environment\n");
    return 1;
  }
#endif

  return 0;
}

auto sys_shutdown() -> void {
  ds_shutdown();
  frame_destroy_window();
  sdl_compat_quit();
#if ENABLE_FTP
  curl_guard.reset();
#endif
}

static auto frontend_set_window_title(void* ctx, const char* title) -> void {
  (void)ctx;
  sdl_compat_set_window_title(title);
}

static auto frontend_on_status_refresh(void* ctx, uint32_t reasons) -> void {
  (void)ctx;
  if ((reasons & linapple_status_debug_frame) != 0U) {
    linapple_video_set_frame_ready(true);
  }
  int drawflags = 0;
  if ((reasons & linapple_status_leds) != 0U) {
    drawflags |= draw_leds;
  }
  if ((reasons & linapple_status_title) != 0U) {
    drawflags |= draw_title;
  }
  if ((reasons & linapple_status_drives) != 0U) {
    drawflags |= draw_button_drives;
  }
  if (drawflags != 0) {
    frame_refresh_status(drawflags);
  }
}

static auto register_frontend_callbacks(bool with_audio) -> void {
  LinappleFrontendCallbacks callbacks{};
  callbacks.abi_version = linapple_frontend_abi_version;
  callbacks.struct_size = sizeof(callbacks);
  callbacks.capabilities =
      linapple_frontend_cap_title | linapple_frontend_cap_status;
  callbacks.on_title_changed = frontend_set_window_title;
  callbacks.on_status_refresh = frontend_on_status_refresh;
  if (with_audio) {
    audio_mixer_bind_frontend_callbacks(&callbacks);
  }
  if (linapple_register_frontend_callbacks(&callbacks) != linapple_ok) {
    error("Could not register the frontend callbacks\n");
  }
}

auto session_init(AppConfig* config) -> int {
  if (app_controller_initialize(config) != 0) {
    return 1;
  }

  register_frontend_callbacks(false);

  if (frame_create_window() != 0) {
    return 1;
  }

  app_controller_load_initial_media(config);

  register_frontend_callbacks(ds_init());
  joy_frontend_initialize();
  mouse_frontend_initialize();
  return 0;
}

auto session_shutdown() -> void {
  linapple_register_frontend_callbacks(nullptr);
  ds_shutdown();
  joy_frontend_shutdown();
  app_controller_shutdown();
}
