// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/sdl3-imgui/DiskChoose.h"

#include <SDL3/SDL_blendmode.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "core/LinAppleCore.h"
#include "frontends/common/FileBrowser.h"
#include "frontends/common/FrontendState.h"
#include "frontends/common/ScopedVideoFrame.h"
#include "frontends/common/VideoStretch.h"
#include "frontends/common/VideoSurface.h"
#include "frontends/sdl3-imgui/Frame.h"
#include "frontends/sdl3-imgui/SDL_Video.h"
#include "frontends/sdl3-imgui/SdlPtr.h"

namespace {

constexpr size_t files_in_screen = 21;
constexpr uint32_t key_delay_ms = 25;
constexpr size_t max_filename = 80;
constexpr size_t normal_length = 60;

auto ensure_selection_visible(DiskChooseState& state,
                              size_t files_per_page) noexcept -> void {
  if (state.act_file < state.first_file) {
    state.first_file = state.act_file;
  } else if (state.act_file >= state.first_file + files_per_page) {
    state.first_file = state.act_file - files_per_page + 1;
  }
}

auto disk_choose_cleanup() -> void {
  disk_choose_state.bg_screen.reset();
  if (disk_choose_state.list_handle != nullptr) {
    file_browser_free_list(disk_choose_state.list_handle);
    disk_choose_state.list_handle = nullptr;
  }
  disk_choose_state.index_file_out = nullptr;
  frame_clear_screen();
}

auto wait_for_dismissal() -> void {
  SDL_Delay(key_delay_ms);
  SDL_Event event;
  while (true) {
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_KEY_DOWN) {
        if (event.key.key == SDLK_F12) {
          linapple_set_mode(app_mode_exit);
          SDL_Event quit_event{};
          quit_event.type = SDL_EVENT_QUIT;
          SDL_PushEvent(&quit_event);
        }
        return;
      }
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        SDL_PushEvent(&event);
        linapple_set_mode(app_mode_exit);
        return;
      }
    }
    SDL_Delay(10);
  }
}

auto prepare_dialog_background() -> bool {
  const ScopedVideoFrame frame(linapple_video_acquire_frame_without_overlay);
  ScopedSurfaceLock lock_screen(screen.get());
  const VideoSurfaceView src_view =
      frame.valid() ? frame.surface_view() : lock_screen.view();

  if (src_view.w <= 0 || src_view.h <= 0) {
    return false;
  }

  disk_choose_state.bg_screen.reset(
      SDL_CreateSurface(src_view.w, src_view.h, SDL_PIXELFORMAT_ARGB8888));
  if (disk_choose_state.bg_screen == nullptr) {
    return false;
  }

  {
    ScopedSurfaceLock lock_bg(disk_choose_state.bg_screen.get());
    video_soft_stretch(src_view, nullptr, lock_bg.view(), nullptr);

    const int blur_w = std::max(1, src_view.w / 16);
    const int blur_h = std::max(1, src_view.h / 16);
    SdlSurfacePtr blur_temp(
        SDL_CreateSurface(blur_w, blur_h, SDL_PIXELFORMAT_ARGB8888));
    if (blur_temp != nullptr) {
      ScopedSurfaceLock lock_blur(blur_temp.get());
      video_soft_stretch(lock_bg.view(), nullptr, lock_blur.view(), nullptr);
      video_soft_stretch(lock_blur.view(), nullptr, lock_bg.view(), nullptr);
    }
  }

  SdlSurfacePtr dim_surface(
      SDL_CreateSurface(src_view.w, src_view.h, SDL_PIXELFORMAT_ARGB8888));
  if (dim_surface != nullptr) {
    const Uint32 dim_color =
        SDL_MapRGBA(SDL_GetPixelFormatDetails(dim_surface->format),
                    SDL_GetSurfacePalette(dim_surface.get()), 0, 0, 0, 160);
    SDL_FillSurfaceRect(dim_surface.get(), nullptr, dim_color);
    SDL_SetSurfaceBlendMode(dim_surface.get(), SDL_BLENDMODE_BLEND);
    SDL_BlitSurface(dim_surface.get(), nullptr,
                    disk_choose_state.bg_screen.get(), nullptr);
  }

  return true;
}
}  // namespace

DiskChooseState disk_choose_state;

auto disk_choose_tick(SDL_Event* event) -> void {
  if (event == nullptr || !disk_choose_state.active ||
      disk_choose_state.list_handle == nullptr ||
      event->type != SDL_EVENT_KEY_DOWN) {
    return;
  }

  const SDL_Keycode key = event->key.key;
  const size_t list_count =
      file_browser_get_count(disk_choose_state.list_handle);
  if (list_count == 0) {
    return;
  }

  bool selection_changed = false;

  switch (key) {
    case SDLK_UP:
    case SDLK_LEFT:
      if (disk_choose_state.act_file > 0) {
        disk_choose_state.act_file--;
        selection_changed = true;
      }
      break;

    case SDLK_DOWN:
    case SDLK_RIGHT:
      if (disk_choose_state.act_file + 1 < list_count) {
        disk_choose_state.act_file++;
        selection_changed = true;
      }
      break;

    case SDLK_PAGEUP:
      disk_choose_state.act_file =
          (disk_choose_state.act_file <= files_in_screen)
              ? 0
              : disk_choose_state.act_file - files_in_screen;
      selection_changed = true;
      break;

    case SDLK_PAGEDOWN:
      disk_choose_state.act_file = std::min(
          disk_choose_state.act_file + files_in_screen, list_count - 1);
      selection_changed = true;
      break;

    case SDLK_HOME:
      disk_choose_state.act_file = 0;
      disk_choose_state.first_file = 0;
      break;

    case SDLK_END:
      disk_choose_state.act_file = list_count - 1;
      selection_changed = true;
      break;

    case SDLK_RETURN: {
      const FileEntry* file_entry = file_browser_get_entry(
          disk_choose_state.list_handle, disk_choose_state.act_file);
      if (file_entry == nullptr) {
        break;
      }
      disk_choose_state.result_filename = file_entry->name;
      disk_choose_state.result_isdir = file_entry_is_dir_type(file_entry);
      if (disk_choose_state.index_file_out != nullptr) {
        *disk_choose_state.index_file_out = disk_choose_state.act_file;
      }
      disk_choose_state.finished = true;
      disk_choose_state.active = false;
      break;
    }

    case SDLK_ESCAPE:
      disk_choose_state.active = false;
      disk_choose_state.cancelled = true;
      break;

    case SDLK_F12: {
      disk_choose_state.active = false;
      disk_choose_state.cancelled = true;
      linapple_set_mode(app_mode_exit);
      SDL_Event quit_event{};
      quit_event.type = SDL_EVENT_QUIT;
      SDL_PushEvent(&quit_event);
      break;
    }

    default: {
      if (std::isalnum(static_cast<unsigned char>(key)) == 0) {
        break;
      }
      const auto target_ch =
          static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
      for (size_t i = 0; i < list_count; ++i) {
        const FileEntry* entry =
            file_browser_get_entry(disk_choose_state.list_handle, i);
        if (entry == nullptr || entry->name[0] == '\0') {
          continue;
        }
        const auto entry_ch = static_cast<char>(
            std::toupper(static_cast<unsigned char>(entry->name[0])));
        if (entry_ch == target_ch) {
          disk_choose_state.act_file = i;
          selection_changed = true;
          break;
        }
      }
      break;
    }
  }

  if (selection_changed) {
    ensure_selection_visible(disk_choose_state, files_in_screen);
  }
}

auto disk_choose_draw() -> void {
  if (!disk_choose_state.active || screen == nullptr) {
    return;
  }

  const float facx_f = static_cast<float>(frontend_state.screen_width) /
                       static_cast<float>(linapple_video_width);
  const float facy_f = static_cast<float>(frontend_state.screen_height) /
                       static_cast<float>(linapple_video_height);
  const double facy = static_cast<double>(facy_f);
  const int screen_w = static_cast<int>(frontend_state.screen_width);

  {
    ScopedSurfaceLock lock_bg(disk_choose_state.bg_screen.get());
    ScopedSurfaceLock lock_screen(screen.get());

    video_soft_stretch(lock_bg.view(), nullptr, lock_screen.view(), nullptr);

    font_print_centered(
        screen_w / 2, static_cast<int>(5 * facy),
        disk_choose_state.current_dir.substr(0, normal_length).c_str(),
        lock_screen.view(), 1.5F * facx_f, 1.3F * facy_f);

    const char* slot_title = disk_browser_get_title(disk_choose_state.slot);
    if (slot_title[0] != '\0') {
      font_print_centered(screen_w / 2, static_cast<int>(20 * facy), slot_title,
                          lock_screen.view(), 1.0F * facx_f, 1.0F * facy_f);
    }

    font_print_centered(screen_w / 2, static_cast<int>(30 * facy),
                        "Press ENTER to choose, or ESC to cancel",
                        lock_screen.view(), 1.0F * facx_f, 1.0F * facy_f);

    const int top_y = static_cast<int>(45 * facy);
    const size_t list_count =
        disk_choose_state.list_handle != nullptr
            ? file_browser_get_count(disk_choose_state.list_handle)
            : 0;

    const Uint32 sel_color =
        SDL_MapRGB(SDL_GetPixelFormatDetails(screen->format),
                   SDL_GetSurfacePalette(screen.get()), 64, 128, 190);

    for (size_t j = 0; j < files_in_screen; ++j) {
      const size_t i = disk_choose_state.first_file + j;
      if (i >= list_count) {
        break;
      }
      const FileEntry* file_entry =
          file_browser_get_entry(disk_choose_state.list_handle, i);
      if (file_entry == nullptr) {
        continue;
      }

      const std::string file_name = file_entry->name;
      const int item_y = static_cast<int>(
          static_cast<double>(top_y) + (static_cast<double>(j) * 15.0 * facy));

      if (i == disk_choose_state.act_file) {
        const int rx = 2;
        const int ry = item_y - 1;
        const auto display_len = std::min(file_name.size(), max_filename);
        const int rw = static_cast<int>(
            static_cast<double>(display_len * font_size_x) * facx_f);
        const int rh = static_cast<int>(9.0 * facy);
        fill_rectangle(lock_screen.view(), rx, ry, rw, rh, sel_color);
      }

      std::array<char, 32> type_size_str{};
      file_entry_format_type_or_size(file_entry, type_size_str.data(),
                                     type_size_str.size());

      font_print(4, item_y, file_name.substr(0, max_filename).c_str(),
                 lock_screen.view(), 1.0F * facx_f, 1.0F * facy_f);
      font_print_right(
          screen_w - static_cast<int>(8.0 * static_cast<double>(facx_f)),
          item_y, type_size_str.data(), lock_screen.view(), 1.0F * facx_f,
          1.0F * facy_f);
    }

    rectangle(lock_screen.view(), 0, top_y - 5, screen_w - 1,
              static_cast<int>(320.0 * facy), video_rgb(255, 255, 255));
    rectangle(lock_screen.view(),
              static_cast<int>(480.0 * static_cast<double>(facx_f)), top_y - 5,
              0, static_cast<int>(320.0 * facy), video_rgb(255, 255, 255));
  }

  frame_refresh();
}

auto choose_image_dialog(int screen_w, int screen_h, const std::string& dir,
                         int slot, FileListGenerator* file_list_generator,
                         std::string& filename, bool& isdir, size_t& index_file)
    -> bool {
  (void)screen_h;
  if (file_list_generator == nullptr) {
    return false;
  }

  const double facx = static_cast<double>(frontend_state.screen_width) /
                      static_cast<double>(linapple_video_width);
  const double facy = static_cast<double>(frontend_state.screen_height) /
                      static_cast<double>(linapple_video_height);

  if (font_sfc == nullptr && !fonts_initialization()) {
    return false;
  }

  if (!prepare_dialog_background()) {
    return false;
  }

  {
    // Main UI thread owns SDL screen surface during modal disk chooser.
    ScopedSurfaceLock lock_bg(disk_choose_state.bg_screen.get());
    ScopedSurfaceLock lock_screen(screen.get());

    video_soft_stretch(lock_bg.view(), nullptr, lock_screen.view(), nullptr);

    font_print_centered(screen_w / 2, static_cast<int>(5 * facy),
                        dir.substr(0, normal_length).c_str(),
                        lock_screen.view(), static_cast<float>(1.5 * facx),
                        static_cast<float>(1.3 * facy));
    font_print_centered(
        screen_w / 2, static_cast<int>(20 * facy),
        file_list_generator->get_starting_message(file_list_generator),
        lock_screen.view(), static_cast<float>(1.0 * facx),
        static_cast<float>(1.0 * facy));
    frame_refresh();
  }

  disk_choose_state.list_handle =
      file_list_generator->generate_file_list(file_list_generator);
  if (disk_choose_state.list_handle == nullptr ||
      file_browser_get_count(disk_choose_state.list_handle) < 1) {
    std::printf("%s\n",
                file_list_generator->get_failure_message(file_list_generator));

    {
      // Main UI thread owns SDL screen surface during modal disk chooser.
      ScopedSurfaceLock lock_screen(screen.get());
      font_print_centered(screen_w / 2, static_cast<int>(30 * facy),
                          "Failure. Press any key!", lock_screen.view(),
                          static_cast<float>(1.4 * facx),
                          static_cast<float>(1.1 * facy));
      frame_refresh();
    }

    wait_for_dismissal();
    disk_choose_cleanup();
    return false;
  }

  disk_choose_state.slot = slot;
  disk_choose_state.current_dir = dir;
  disk_choose_state.act_file = index_file;
  if (disk_choose_state.act_file >=
      file_browser_get_count(disk_choose_state.list_handle)) {
    disk_choose_state.act_file = 0;
  }
  disk_choose_state.first_file =
      (disk_choose_state.act_file > files_in_screen / 2)
          ? disk_choose_state.act_file - (files_in_screen / 2)
          : 0;
  disk_choose_state.active = true;
  disk_choose_state.finished = false;
  disk_choose_state.cancelled = false;
  disk_choose_state.index_file_out = &index_file;

  // The debugger's modes can be left but not set again, so a chooser opened
  // from the debugger leaves the mode alone.
  const AppMode old_mode = linapple_get_mode();
  const bool in_debugger =
      old_mode == app_mode_debug || old_mode == app_mode_stepping;
  if (!in_debugger) {
    linapple_set_mode(app_mode_disk_choose);
  }

  while (disk_choose_state.active) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        SDL_PushEvent(&event);
        linapple_set_mode(app_mode_exit);
        disk_choose_state.active = false;
        disk_choose_state.cancelled = true;
        break;
      }
      disk_choose_tick(&event);
    }

    {
      // Main UI thread owns SDL screen surface during modal disk chooser.
      disk_choose_draw();
    }
    SDL_Delay(10);
  }

  if (!in_debugger && linapple_get_mode() != app_mode_exit) {
    linapple_set_mode(old_mode);
  }
  disk_choose_cleanup();

  if (disk_choose_state.finished) {
    filename = disk_choose_state.result_filename;
    isdir = disk_choose_state.result_isdir;
    return true;
  }

  return false;
}

auto choose_an_image(int screen_w, int screen_h,
                     const std::string& incoming_dir, int slot,
                     std::string& filename, bool& isdir, size_t& index_file)
    -> bool {
  const std::string supported_exts = file_browser_supported_extensions(slot);
  FileListGenerator* generator = file_browser_create_local_generator(
      incoming_dir.c_str(), supported_exts.c_str());
  if (generator == nullptr) {
    return false;
  }

  const bool result =
      choose_image_dialog(screen_w, screen_h, incoming_dir, slot, generator,
                          filename, isdir, index_file);
  generator->destroy(generator);
  return result;
}
