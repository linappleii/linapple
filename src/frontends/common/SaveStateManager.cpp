// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/common/SaveStateManager.h"

#include <unistd.h>

#include <array>

#include "core/LinAppleCore.h"
#include "frontends/common/FrontendLog.h"
#include "frontends/common/FrontendConfig.h"
#include "core/Util_Text.h"
#include "frontends/common/MouseFrontend.h"

static constexpr const char* default_snapshot_name = "SaveState.aws";

bool save_state_on_exit = false;

static std::array<char, frontend_config::path_max> save_state_filename{};

static auto resolve_snapshot_filename() -> const char* {
  if (save_state_filename[0] != '\0') {
    return save_state_filename.data();
  }
  return default_snapshot_name;
}

auto save_state_get_filename() -> const char* {
  return save_state_filename.data();
}

auto save_state_set_filename(const char* filename) -> void {
  if (filename == nullptr || *filename == '\0') {
    save_state_filename[0] = '\0';
    return;
  }
  util_safe_strcpy(save_state_filename.data(), filename,
                   save_state_filename.size());
}

auto save_state_load() -> bool {
  const char* filename = resolve_snapshot_filename();
  if (linapple_snapshot_load_file(filename) != linapple_ok) {
    return false;
  }
  // A load may change which slot holds the mouse card.
  mouse_frontend_initialize();
  frontend_log::info("Loaded save state from: %s\n", filename);
  return true;
}

auto save_state_save() -> void {
  const char* filename = resolve_snapshot_filename();
  if (linapple_snapshot_save_file(filename) == linapple_ok) {
    frontend_log::info("Saved state to: %s\n", filename);
  }
}

auto save_state_startup() -> void {
  static bool done = false;
  if (done) {
    return;
  }
  done = true;

  if (save_state_filename[0] != '\0') {
    save_state_load();
    return;
  }

  if (save_state_on_exit && access(default_snapshot_name, F_OK) == 0) {
    save_state_set_filename(default_snapshot_name);
    save_state_load();
  }
}

auto save_state_shutdown() -> void {
  static bool done = false;
  if (done || !save_state_on_exit) {
    return;
  }
  done = true;

  save_state_save();
}
