/* SPDX-License-Identifier: GPL-2.0-only */
/* Pure-C99 headless frontend smoke test exercising the entire LinApple
   Frontend ABI without any C++ headers or internal emulator includes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "apple2/peripherals/Peripheral_Storage.h"
#include "core/LinAppleCore.h"

typedef struct SmokeState {
  int title_events;
  char last_title[128];
} SmokeState;

static void on_title_changed(void* ctx, const char* title) {
  SmokeState* st = (SmokeState*)ctx;
  if (st == NULL) {
    return;
  }
  st->title_events += 1;
  if (title != NULL) {
    strncpy(st->last_title, title, sizeof(st->last_title) - 1);
    st->last_title[sizeof(st->last_title) - 1] = '\0';
  }
}

static int fail(const char* msg) {
  fprintf(stderr, "test-frontend-abi-smoke FAIL: %s\n", msg);
  return 1;
}

int main(void) {
  if (linapple_abi_version() != linapple_frontend_abi_version) {
    return fail("ABI version mismatch");
  }

  SmokeState state;
  memset(&state, 0, sizeof(state));

  LinappleFrontendCallbacks cb;
  memset(&cb, 0, sizeof(cb));
  cb.abi_version = linapple_frontend_abi_version;
  cb.struct_size = (uint32_t)sizeof(cb);
  cb.capabilities = linapple_frontend_cap_title;
  cb.ctx = &state;
  cb.on_title_changed = on_title_changed;

  if (linapple_register_frontend_callbacks(&cb) != linapple_ok) {
    return fail("linapple_register_frontend_callbacks failed");
  }

  if (linapple_set_machine_type(linapple_machine_apple2e_enhanced) !=
      linapple_ok) {
    return fail("linapple_set_machine_type failed");
  }

  /* Requested so the storage count below holds whatever the default slots
     are. */
  linapple_request_card_for_run("linapple.disk_II");

  if (linapple_init() != 0) {
    return fail("linapple_init failed");
  }

  linapple_set_mode(app_mode_running);
  uint32_t frame_cycles = linapple_get_frame_cycles();
  if (frame_cycles == 0U) {
    linapple_shutdown();
    return fail("linapple_get_frame_cycles returned 0");
  }

  for (int i = 0; i < 3; ++i) {
    (void)linapple_run_frame(frame_cycles);
  }

  LinappleFrameView view;
  memset(&view, 0, sizeof(view));
  if (linapple_video_acquire_frame(&view) != linapple_ok) {
    linapple_shutdown();
    return fail("linapple_video_acquire_frame failed");
  }
  if (view.pixels == NULL || view.width != linapple_video_width ||
      view.height != linapple_video_height) {
    linapple_video_release_frame();
    linapple_shutdown();
    return fail("invalid framebuffer view dimensions");
  }
  linapple_video_release_frame();

  LinappleTextScreen screen;
  memset(&screen, 0, sizeof(screen));
  if (!linapple_video_read_text_screen(&screen)) {
    linapple_shutdown();
    return fail("linapple_video_read_text_screen failed");
  }

  size_t active_count = linapple_peripheral_active_count();
  if (active_count == 0U) {
    linapple_shutdown();
    return fail("expected at least one active peripheral");
  }

  size_t storage_controllers = 0;
  for (size_t i = 0; i < active_count; ++i) {
    LinappleSlotDeviceInfo dev;
    memset(&dev, 0, sizeof(dev));
    if (linapple_peripheral_get_active(i, &dev) != linapple_ok) {
      linapple_shutdown();
      return fail("linapple_peripheral_get_active failed");
    }

    PeripheralStorageInfo sinfo;
    memset(&sinfo, 0, sizeof(sinfo));
    size_t sz = sizeof(sinfo);
    if (linapple_peripheral_query_by_id(dev.slot, dev.id,
                                        PERIPHERAL_QUERY_STORAGE_INFO,
                               &sinfo, &sz) == peripheral_ok &&
        sz == sizeof(sinfo) &&
        sinfo.abi_version == peripheral_storage_abi_version) {
      storage_controllers += 1;
    }
  }
#ifdef ENABLE_PERIPHERAL_DISK
  const size_t expected_storage_controllers = 1;
#else
  const size_t expected_storage_controllers = 0;
#endif
  if (storage_controllers != expected_storage_controllers) {
    fprintf(stderr, "storage controllers: %zu\n", storage_controllers);
    linapple_shutdown();
    return fail("unexpected number of storage controllers");
  }

  linapple_register_frontend_callbacks(NULL);
  linapple_shutdown();
  return 0;
}
