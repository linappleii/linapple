// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/LinAppleCore.h"
#include "frontends/common/FrontendConfig.h"

constexpr size_t ftp_user_pass_max_len = 512;

// What a frontend keeps between frames and across a restart: the window, the
// directories its dialogs open in and the FTP settings. The core never reads
// any of it.
struct FrontendState {
  bool restart = false;
  bool fullscreen = false;
  uint32_t screen_width = linapple_video_width;
  uint32_t screen_height = linapple_video_height;
  bool reset_timing = false;
  std::array<char, frontend_config::path_max> current_dir{};
  std::array<char, frontend_config::path_max> hdd_dir{};
  std::array<char, frontend_config::path_max> save_state_dir{};
  std::array<char, frontend_config::path_max> ftp_local_dir{};
  std::array<char, frontend_config::path_max> ftp_server{};
  std::array<char, frontend_config::path_max> ftp_server_hdd{};
  std::array<char, ftp_user_pass_max_len> ftp_user_pass{
      "anonymous:mymail@hotmail.com"};
};

extern FrontendState frontend_state;
