// SPDX-License-Identifier: GPL-2.0-only

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Peripheral.h"
#include "Peripheral_Types.h"
#include "apple2/Apple2Types.h"
#include "apple2/CPU.h"
#include "apple2/Memory.h"
#include "apple2/Video.h"
#include "apple2/peripherals/Peripheral_Internal.h"
#include "apple2/peripherals/harddisk/HarddiskCommands.h"
#include "core/Asset.h"
#include "core/CoreState.h"
#include "core/Registry.h"
#include "doctest.h"
#include "frontends/common/AppConfig.h"
#include "frontends/common/Frontend.h"
#include "frontends/common/FrontendState.h"
#include "frontends/common/HarddiskFrontend.h"
#include "frontends/common/KeyboardMaps.h"
#include "frontends/common/KeyboardTranslator.h"
#include "frontends/common/MouseFrontend.h"
#include "frontends/common/SaveStateManager.h"
#include "frontends/common/sdl/JoystickFrontend.h"
#include "frontends/common/sdl/MouseInput.h"
#include "frontends/sdl3/DiskChoose.h"
#include "frontends/sdl3/Frame.h"
#include "frontends/sdl3/SdlBackend.h"
#include "frontends/sdl3/SdlPtr.h"
#include "linapple/LinAppleCore.h"
#include "test_fixtures.h"
#include "test_fixtures_core.h"

auto ds_init() -> bool { return true; }
auto ds_shutdown() -> void {}

TEST_CASE("SDL3 Frontend In-Window Session Restart") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO);
  REQUIRE(init_result);

  AppConfig config{};
  app_config_default(&config);

  // Initial session startup creates the window
  int res1 = session_init(&config);
  REQUIRE(res1 == 0);
  REQUIRE(window != nullptr);
  SDL_Window* orig_window = window.get();
  SDL_Renderer* orig_renderer = renderer.get();

  // Session shutdown on restart preserves the window for in-window reboot
  session_shutdown();
  CHECK(window.get() == orig_window);
  CHECK(renderer.get() == orig_renderer);

  // Second session startup reuses the existing window without creating a second
  // window
  int res2 = session_init(&config);
  REQUIRE(res2 == 0);
  CHECK(window.get() == orig_window);
  CHECK(renderer.get() == orig_renderer);

  session_shutdown();
  sys_shutdown();
  asset_quit();

  // Complete system shutdown destroys all window and rendering resources
  CHECK(window == nullptr);
  CHECK(renderer == nullptr);
  CHECK(screen == nullptr);
  CHECK(texture == nullptr);
}

TEST_CASE("SDL3 Frontend Initialization and Screen Scaling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  // Set scaled screen resolution (e.g. Screen Factor = 2 => 1120x768)
  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Verify that screen surface matches the configured screen width and height
  CHECK(screen->w == 1120);
  CHECK(screen->h == 768);
  CHECK(window_resized == true);

  // Cleanup
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend draw_frame_window Scaled Stretching") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;
  system_state.mode = app_mode_logo;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Set distinct test pixels in video output buffer
  uint32_t* output = video_get_output_buffer();
  REQUIRE(output != nullptr);
  output[0] = 0x00FF0000;                               // Top-left: Red
  output[559] = 0x0000FF00;                             // Top-right: Green
  output[static_cast<size_t>(383) * 560] = 0x000000FF;  // Bottom-left: Blue
  output[(static_cast<size_t>(383) * 560) + 559] =
      0x00FFFFFF;  // Bottom-right: White

  frame_ready = true;
  draw_frame_window();

  // Inspect the scaled pixels on show (1120x768): with a software renderer
  // the frontend draws into the window surface and has no renderer.
  SDL_Surface* shown =
      renderer == nullptr ? SDL_GetWindowSurface(window.get()) : screen.get();
  REQUIRE(shown != nullptr);
  const auto* screen_pixels = reinterpret_cast<const uint32_t*>(shown->pixels);
  int pitch_pixels = shown->pitch / 4;

  CHECK(screen_pixels[0] == 0x00FF0000);
  CHECK(screen_pixels[1119] == 0x0000FF00);
  CHECK(screen_pixels[static_cast<size_t>(767) * pitch_pixels] == 0x000000FF);
  CHECK(screen_pixels[(static_cast<size_t>(767) * pitch_pixels) + 1119] ==
        0x00FFFFFF);

  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

// With only a software renderer (the dummy driver's), frames go into the
// window surface, and after the first one only the rows that changed.
TEST_CASE("SDL3 Frontend Draws Only Changed Rows Into the Window Surface") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  REQUIRE(SDL_Init(SDL_INIT_VIDEO));
  REQUIRE(asset_init());
  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;
  system_state.mode = app_mode_logo;
  REQUIRE(frame_create_window() == 0);
  REQUIRE(renderer == nullptr);
  SDL_Surface* shown = SDL_GetWindowSurface(window.get());
  REQUIRE(shown != nullptr);

  // At 2x, source row 100 is window rows 200 and 201. The marker sits far
  // from them, so only a full redraw would paint over it.
  constexpr int width = 1120;
  constexpr int height = 768;
  constexpr int changed_row = 100;
  constexpr int marker_xy = 5;
  constexpr int probe_x = 10;
  constexpr uint32_t background = 0x00102030;
  constexpr uint32_t changed = 0x00FF0000;
  constexpr uint32_t marker = 0x00ABCDEF;
  auto pixel_at = [](const SDL_Surface* s, int x, int y) -> uint32_t {
    const auto* row = reinterpret_cast<const uint32_t*>(
        static_cast<const uint8_t*>(s->pixels) +
        (static_cast<ptrdiff_t>(y) * s->pitch));
    return row[x];
  };

  uint32_t* output = video_get_output_buffer();
  REQUIRE(output != nullptr);
  const size_t pixels = static_cast<size_t>(SCREEN_WIDTH) * SCREEN_HEIGHT;
  std::fill(output, output + pixels, background);
  // A new window's first frame goes through screen and the next is drawn
  // whole; only after that are the rows narrowed to those that changed.
  frame_ready = true;
  draw_frame_window();
  frame_ready = true;
  draw_frame_window();
  CHECK(pixel_at(shown, 0, 0) == background);
  CHECK(pixel_at(shown, width - 1, height - 1) == background);

  auto* marker_row = reinterpret_cast<uint32_t*>(
      static_cast<uint8_t*>(shown->pixels) +
      (static_cast<ptrdiff_t>(marker_xy) * shown->pitch));
  marker_row[marker_xy] = marker;
  std::fill(output + (static_cast<size_t>(changed_row) * SCREEN_WIDTH),
            output + (static_cast<size_t>(changed_row + 1) * SCREEN_WIDTH),
            changed);
  frame_ready = true;
  draw_frame_window();
  CHECK(pixel_at(shown, probe_x, (2 * changed_row) - 1) == background);
  CHECK(pixel_at(shown, probe_x, 2 * changed_row) == changed);
  CHECK(pixel_at(shown, probe_x, (2 * changed_row) + 1) == changed);
  CHECK(pixel_at(shown, probe_x, (2 * changed_row) + 2) == background);
  CHECK(pixel_at(shown, marker_xy, marker_xy) == marker);

  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

namespace {

// SDL3's dummy window takes the dummy display's 1024x768 in fullscreen: the
// picture fitted between margins above and below.
constexpr int tv_width = 1280;
constexpr int tv_height = 720;
constexpr int fullscreen_width = 1024;
constexpr int fullscreen_height = 768;
constexpr int picture_x = 0;
constexpr int picture_y = 33;
constexpr int picture_w = 1024;
constexpr int picture_h = 702;
constexpr SDL_Point margin_a{512, 16};
constexpr SDL_Point margin_b{512, 751};
constexpr uint32_t rgb_mask = 0x00FFFFFFU;
constexpr SDL_Point picture_point{512, 384};

// The dummy video driver, initialised for one case and quit however it ends.
struct DummyVideo {
  DummyVideo() {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    REQUIRE(SDL_Init(SDL_INIT_VIDEO));
  }
  ~DummyVideo() { SDL_Quit(); }
  DummyVideo(const DummyVideo&) = delete;
  auto operator=(const DummyVideo&) -> DummyVideo& = delete;
  DummyVideo(DummyVideo&&) = delete;
  auto operator=(DummyVideo&&) -> DummyVideo& = delete;
};

// The frontend's assets, loaded for one case and released however it ends.
struct Assets {
  Assets() { REQUIRE(asset_init()); }
  ~Assets() { asset_quit(); }
  Assets(const Assets&) = delete;
  auto operator=(const Assets&) -> Assets& = delete;
  Assets(Assets&&) = delete;
  auto operator=(Assets&&) -> Assets& = delete;
};

// The frontend's window, in fullscreen, put back and destroyed however the
// case ends.
struct FullscreenWindow {
  FullscreenWindow() {
    frontend_state.screen_width = tv_width;
    frontend_state.screen_height = tv_height;
    system_state.mode = app_mode_logo;
    REQUIRE(frame_create_window() == 0);
    set_fullscreen_mode();
  }
  ~FullscreenWindow() {
    set_normal_mode();
    frame_destroy_window();
  }
  FullscreenWindow(const FullscreenWindow&) = delete;
  auto operator=(const FullscreenWindow&) -> FullscreenWindow& = delete;
  FullscreenWindow(FullscreenWindow&&) = delete;
  auto operator=(FullscreenWindow&&) -> FullscreenWindow& = delete;
};

// A fullscreen window on the dummy driver, drawn through the window surface
// (the software renderer).
struct FullscreenWindowSurface {
  DummyVideo video;
  Assets assets;
  FullscreenWindow fullscreen;
  SDL_Surface* shown = nullptr;

  FullscreenWindowSurface() {
    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(window.get(), &w, &h);
    REQUIRE(w == fullscreen_width);
    REQUIRE(h == fullscreen_height);
    frame_on_resize(w, h);
    REQUIRE(renderer == nullptr);
    shown = SDL_GetWindowSurface(window.get());
    REQUIRE(shown != nullptr);
    REQUIRE(shown->w == screen->w);
    REQUIRE(shown->h == screen->h);
    REQUIRE(new_rect.x == picture_x);
    REQUIRE(new_rect.y == picture_y);
    REQUIRE(new_rect.w == picture_w);
    REQUIRE(new_rect.h == picture_h);
  }
  ~FullscreenWindowSurface() = default;
  FullscreenWindowSurface(const FullscreenWindowSurface&) = delete;
  auto operator=(const FullscreenWindowSurface&)
      -> FullscreenWindowSurface& = delete;
  FullscreenWindowSurface(FullscreenWindowSurface&&) = delete;
  auto operator=(FullscreenWindowSurface&&)
      -> FullscreenWindowSurface& = delete;

  // One emulator frame of a single colour, drawn.
  static auto draw(uint32_t colour) -> void {
    uint32_t* output = video_get_output_buffer();
    REQUIRE(output != nullptr);
    const size_t pixels = static_cast<size_t>(SCREEN_WIDTH) * SCREEN_HEIGHT;
    std::fill(output, output + pixels, colour);
    frame_ready = true;
    draw_frame_window();
  }
  auto at(SDL_Point p) const -> uint32_t* {
    return reinterpret_cast<uint32_t*>(
               static_cast<uint8_t*>(shown->pixels) +
               (static_cast<ptrdiff_t>(p.y) * shown->pitch)) +
           p.x;
  }
  auto pixel(SDL_Point p) const -> uint32_t { return *at(p) & rgb_mask; }
  auto set_pixel(SDL_Point p, uint32_t colour) const -> void {
    *at(p) = colour;
  }
};

constexpr uint32_t picture_colour = 0x00336699;

}  // namespace

// The Disk Chooser draws across the whole of screen, margins included, and
// shows it; closing it clears screen. The next frame must clear the margins
// on the window surface too, not only redraw the picture. In fullscreen
// the dummy window takes the dummy display's 1024x768, and the picture
// (1024x702) sits between margins above and below.
TEST_CASE(
    "SDL3 Frontend Clears the Window Surface's Margins After the Disk "
    "Chooser") {
  const FullscreenWindowSurface fws;
  constexpr uint32_t white = 0x00FFFFFF;

  FullscreenWindowSurface::draw(picture_colour);
  FullscreenWindowSurface::draw(picture_colour);

  // What the Disk Chooser does: draw over all of screen and show it.
  SDL_FillSurfaceRect(screen.get(), nullptr, white);
  frame_refresh();
  REQUIRE(fws.pixel(margin_a) == white);
  REQUIRE(fws.pixel(margin_b) == white);

  // Closing it clears screen; the next frame must clear the margins.
  frame_clear_screen();
  FullscreenWindowSurface::draw(picture_colour);
  CHECK(fws.pixel(margin_a) == 0);
  CHECK(fws.pixel(margin_b) == 0);
  CHECK(fws.pixel(picture_point) == picture_colour);
}

// After an expose the window may have lost what was on it: the next frame is
// shown whole, margins included, not only the rows that changed.
TEST_CASE("SDL3 Frontend Shows the Whole Window After an Expose") {
  const FullscreenWindowSurface fws;
  constexpr uint32_t marker = 0x00ABCDEF;

  FullscreenWindowSurface::draw(picture_colour);
  FullscreenWindowSurface::draw(picture_colour);
  // Something else drew on the window (as when it was covered).
  fws.set_pixel(margin_a, marker);
  fws.set_pixel(picture_point, marker);
  frame_on_expose();
  FullscreenWindowSurface::draw(picture_colour);
  CHECK(fws.pixel(margin_a) == 0);
  CHECK(fws.pixel(picture_point) == picture_colour);
}

// A resize gives screen and the window surface new pixels: the next frame is
// shown whole, margins included, not only the rows that changed.
TEST_CASE("SDL3 Frontend Shows the Whole Window After a Resize") {
  FullscreenWindowSurface fws;
  constexpr uint32_t marker = 0x00ABCDEF;

  FullscreenWindowSurface::draw(picture_colour);
  FullscreenWindowSurface::draw(picture_colour);
  fws.set_pixel(margin_a, marker);
  fws.set_pixel(picture_point, marker);
  frame_on_resize(fullscreen_width, fullscreen_height);
  fws.shown = SDL_GetWindowSurface(window.get());
  REQUIRE(fws.shown != nullptr);
  FullscreenWindowSurface::draw(picture_colour);
  CHECK(fws.pixel(margin_a) == 0);
  CHECK(fws.pixel(picture_point) == picture_colour);
}

TEST_CASE("SDL3 Frontend Fullscreen Toggle Preserves Scaled Dimensions") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  // 1. Configure scaled resolution (Screen Factor = 2 => 1120x768)
  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);
  CHECK(screen->w == 1120);
  CHECK(screen->h == 768);

  // 2. Toggle into fullscreen mode
  set_fullscreen_mode();
  // Simulate monitor resolution delivered via SDL resize event in fullscreen
  frame_on_resize(1920, 1080);
  CHECK(screen->w == 1920);
  CHECK(screen->h == 1080);

  // In 1920x1080 fullscreen, 4:3 / 560x384 aspect ratio should be preserved
  // target_w = 1575, target_h = 1080, offset_x = (1920 - 1575) / 2 = 172
  CHECK(new_rect.w == 1575);
  CHECK(new_rect.h == 1080);
  CHECK(new_rect.x == 172);
  CHECK(new_rect.y == 0);

  const MousePictureRect letterbox = frame_picture_rect();
  CHECK(letterbox.x == 172);
  CHECK(letterbox.y == 0);
  CHECK(letterbox.w == 1575);
  CHECK(letterbox.h == 1080);

  // 3. Return to windowed mode (F6)
  set_normal_mode();

  // Windowed mode must restore original configured dimensions and full rect
  CHECK(frontend_state.screen_width == 1120);
  CHECK(frontend_state.screen_height == 768);
  CHECK(screen->w == 1120);
  CHECK(screen->h == 768);
  CHECK(new_rect.w == 1120);
  CHECK(new_rect.h == 768);
  CHECK(new_rect.x == 0);
  CHECK(new_rect.y == 0);

  const MousePictureRect window = frame_picture_rect();
  CHECK(window.x == 0);
  CHECK(window.y == 0);
  CHECK(window.w == 1120);
  CHECK(window.h == 768);

  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Help Screen Quit Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Push an SDL_EVENT_QUIT event into the event queue
  SDL_Event quit_event{};
  quit_event.type = SDL_EVENT_QUIT;
  bool push_result = SDL_PushEvent(&quit_event);
  REQUIRE(push_result);

  // frame_show_help_screen should not hang or discard the quit event
  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  // Verify that SDL_EVENT_QUIT was re-pushed and is available in the event
  // queue
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_QUIT);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Help Screen Key Down Dismissal") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Push an SDL_EVENT_KEY_DOWN event into the event queue
  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_SPACE;
  key_event.key.down = true;
  bool push_result = SDL_PushEvent(&key_event);
  REQUIRE(push_result);

  // frame_show_help_screen should immediately consume the key event and dismiss
  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  // Verify that the event queue is drained
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 0);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Help Screen Window Close Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Push an SDL_EVENT_WINDOW_CLOSE_REQUESTED event into the event queue
  SDL_Event close_event{};
  close_event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  bool push_result = SDL_PushEvent(&close_event);
  REQUIRE(push_result);

  // frame_show_help_screen should not hang or discard the window close event
  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  // Verify that SDL_EVENT_WINDOW_CLOSE_REQUESTED was re-pushed and is available
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Main Event Handler Window Close Request") {
  system_state.mode = app_mode_running;
  SDL_Event close_event{};
  close_event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  sdl_handle_event(&close_event);
  CHECK(system_state.mode == app_mode_exit);
}

TEST_CASE("SDL3 Frontend Help Screen Scaling at High Screen Factors") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  // Screen Factor = 3 => 1680x1152
  frontend_state.screen_width = 1680;
  frontend_state.screen_height = 1152;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  // Set distinct test pixel in video output buffer
  uint32_t* output = video_get_output_buffer();
  REQUIRE(output != nullptr);
  output[0] = 0x00FF0000;  // Red

  // Queue a keydown event so frame_show_help_screen exits immediately after
  // rendering
  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_ESCAPE;
  REQUIRE(SDL_PushEvent(&key_event));

  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  // Verify that after dismissal, screen is properly restored with the
  // emulator frame
  const auto* screen_pixels = reinterpret_cast<const uint32_t*>(screen->pixels);
  CHECK(screen_pixels[0] == 0x00FF0000);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE(
    "SDL3 Frontend Help Screen Dismissal Clears Fullscreen Pillarbox Margins") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Switch to Fullscreen and simulate 1920x1080 resolution
  set_fullscreen_mode();
  frame_on_resize(1920, 1080);
  REQUIRE(screen->w == 1920);
  REQUIRE(screen->h == 1080);

  // new_rect in 1920x1080: x = 172, w = 1575
  // The pillarbox margins are x < 172 and x >= 1747

  // Queue key event so frame_show_help_screen dismisses immediately
  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_SPACE;
  REQUIRE(SDL_PushEvent(&key_event));

  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  const auto* screen_pixels = reinterpret_cast<const uint32_t*>(screen->pixels);
  int pitch_pixels = screen->pitch / 4;

  // Simulate next emulator frame rendering after help screen was dismissed
  frame_ready = true;
  draw_frame_window();

  int nonzero_left_margin = 0;
  for (int y = 0; y < 1080; ++y) {
    for (int x = 0; x < 172; ++x) {
      if (screen_pixels[(y * pitch_pixels) + x] != 0) {
        nonzero_left_margin++;
      }
    }
  }
  CHECK(nonzero_left_margin == 0);

  int nonzero_right_margin = 0;
  for (int y = 0; y < 1080; ++y) {
    for (int x = 1747; x < 1920; ++x) {
      if (screen_pixels[(y * pitch_pixels) + x] != 0) {
        nonzero_right_margin++;
      }
    }
  }
  CHECK(nonzero_right_margin == 0);

  set_normal_mode();

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Disk Chooser Modal Outline Borders Rendered") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  frontend_state.screen_width = 560;
  frontend_state.screen_height = 384;

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  // Set up disk choose state
  disk_choose_state.active = true;
  disk_choose_state.slot = 6;
  disk_choose_state.bg_screen.reset(
      SDL_CreateSurface(560, 384, SDL_PIXELFORMAT_ARGB8888));
  disk_choose_state.list_handle = nullptr;

  disk_choose_draw();

  const auto* screen_pixels = reinterpret_cast<const uint32_t*>(screen->pixels);
  int pitch_pixels = screen->pitch / 4;

  const int sx = 560;
  const int sy = 384;
  const double facy =
      static_cast<double>(sy) / static_cast<double>(SCREEN_HEIGHT);
  const int topx = static_cast<int>(45 * facy);
  const int box_y = topx - 5;
  const int box_h = static_cast<int>(320.0 * facy);

  // 1. Left border at x = 0
  CHECK(screen_pixels[((box_y + 10) * pitch_pixels) + 0] == 0x00FFFFFF);

  // 2. Top border at y = box_y
  CHECK(screen_pixels[(box_y * pitch_pixels) + (sx / 2)] == 0x00FFFFFF);

  // 3. Bottom border at y = box_y + box_h
  CHECK(screen_pixels[((box_y + box_h) * pitch_pixels) + (sx / 2)] ==
        0x00FFFFFF);

  // 4. Right border at x = sx - 1
  CHECK(screen_pixels[((box_y + 10) * pitch_pixels) + (sx - 1)] == 0x00FFFFFF);

  // 5. Vertical column separator at x = 480
  CHECK(screen_pixels[((box_y + 10) * pitch_pixels) + 480] == 0x00FFFFFF);

  // Teardown
  disk_choose_state.active = false;
  disk_choose_state.bg_screen.reset();
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Help Screen F12 Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  system_state.mode = app_mode_running;

  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_F12;
  key_event.key.down = true;
  bool push_result = SDL_PushEvent(&key_event);
  REQUIRE(push_result);

  frame_show_help_screen(static_cast<int>(frontend_state.screen_width),
                         static_cast<int>(frontend_state.screen_height));

  CHECK(system_state.mode == app_mode_exit);

  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_QUIT);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Disk Choose Quit Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  system_state.mode = app_mode_running;

  // Push an SDL_EVENT_QUIT event into the event queue
  SDL_Event quit_event{};
  quit_event.type = SDL_EVENT_QUIT;
  bool push_result = SDL_PushEvent(&quit_event);
  REQUIRE(push_result);

  std::string filename;
  bool isdir = false;
  size_t index_file = 0;
  bool chosen = choose_an_image(static_cast<int>(frontend_state.screen_width),
                                static_cast<int>(frontend_state.screen_height),
                                ".", 6, filename, isdir, index_file);
  CHECK(!chosen);
  CHECK(system_state.mode == app_mode_exit);

  // Verify that SDL_EVENT_QUIT was re-pushed and is available in the event
  // queue
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_QUIT);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Disk Choose Key Down Dismissal") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  system_state.mode = app_mode_running;

  // Push an ESCAPE key down event into the event queue
  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_ESCAPE;
  key_event.key.down = true;
  bool push_result = SDL_PushEvent(&key_event);
  REQUIRE(push_result);

  std::string filename;
  bool isdir = false;
  size_t index_file = 0;
  bool chosen = choose_an_image(static_cast<int>(frontend_state.screen_width),
                                static_cast<int>(frontend_state.screen_height),
                                ".", 6, filename, isdir, index_file);
  CHECK(!chosen);
  CHECK(system_state.mode == app_mode_running);

  // Verify that the event queue is drained
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 0);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Disk Choose Window Close Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  system_state.mode = app_mode_running;

  // Push an SDL_EVENT_WINDOW_CLOSE_REQUESTED event into the event queue
  SDL_Event close_event{};
  close_event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  bool push_result = SDL_PushEvent(&close_event);
  REQUIRE(push_result);

  std::string filename;
  bool isdir = false;
  size_t index_file = 0;
  bool chosen = choose_an_image(static_cast<int>(frontend_state.screen_width),
                                static_cast<int>(frontend_state.screen_height),
                                ".", 6, filename, isdir, index_file);
  CHECK(!chosen);
  CHECK(system_state.mode == app_mode_exit);

  // Verify that SDL_EVENT_WINDOW_CLOSE_REQUESTED was re-pushed and is available
  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Disk Choose F12 Event Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
  REQUIRE(init_result);
  REQUIRE(asset_init());

  AppConfig config{};
  app_config_default(&config);

  int win_result = frame_create_window();
  REQUIRE(win_result == 0);
  REQUIRE(screen != nullptr);

  system_state.mode = app_mode_running;

  SDL_Event key_event{};
  key_event.type = SDL_EVENT_KEY_DOWN;
  key_event.key.key = SDLK_F12;
  key_event.key.down = true;
  bool push_result = SDL_PushEvent(&key_event);
  REQUIRE(push_result);

  std::string filename;
  bool isdir = false;
  size_t index_file = 0;
  bool chosen = choose_an_image(static_cast<int>(frontend_state.screen_width),
                                static_cast<int>(frontend_state.screen_height),
                                ".", 6, filename, isdir, index_file);
  CHECK(!chosen);
  CHECK(system_state.mode == app_mode_exit);

  SDL_Event polled_event{};
  int count = SDL_PeepEvents(&polled_event, 1, SDL_GETEVENT, SDL_EVENT_FIRST,
                             SDL_EVENT_LAST);
  CHECK(count == 1);
  CHECK(polled_event.type == SDL_EVENT_QUIT);

  // Teardown
  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

TEST_CASE("SDL3 Frontend Joystick Config Out-of-Range Handling") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  bool init_result = SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_VIDEO);
  REQUIRE(init_result);

  // Set out-of-bounds joy_type values in registry
  save(cfg_joy_type1, 9999);
  save(cfg_joy_type2, 8888);

  // joy_frontend_initialize should safely clamp / default to 0 without
  // out-of-bounds access
  CHECK_NOTHROW(joy_frontend_initialize());

  // Operations on out-of-range initialized joysticks must be safe
  CHECK_NOTHROW(joy_frontend_update());
  CHECK_NOTHROW(joy_frontend_is_mouse_emulation_active());
  CHECK_NOTHROW(joy_frontend_process_mouse_motion(100, 200, 100, 200));
  CHECK_NOTHROW(joy_frontend_process_mouse_button(0, true));
  CHECK_NOTHROW(joy_frontend_process_key(SDLK_KP_1, false, true, false));

  joy_frontend_shutdown();
  SDL_Quit();
}

#ifdef ENABLE_PERIPHERAL_JOYSTICK
namespace {

constexpr uint16_t addr_switch0 = 0xC061;
constexpr uint8_t switch_bit = 0x80;

// The game port alone in slot 0 of an Enhanced //e, read through the memory
// map as the 6502 would read it. Commands queue until a slice boundary, so
// the fixture settles them the way linapple_run_frame does.
struct GamePortOnly {
  Apple2Type saved_type{current_apple2_type};
  CpuInstance* saved_cpu{cpu_get_active_context()};
  CpuInstance cpu{};

  GamePortOnly() {
    cpu_set_active_context(&cpu);
    current_apple2_type = A2TYPE_APPLE2EENHANCED;
    // The pre-initialisation installs the motherboard's switch-input handlers.
    mem_pre_initialize();
    REQUIRE(mem_initialize() == 0);
    peripheral_manager_init();
    Peripheral* joystick = peripheral_find_internal("linapple.joystick");
    REQUIRE(joystick != nullptr);
    REQUIRE(peripheral_register(joystick, 0) == 0);
    peripheral_manager_reset();
  }

  ~GamePortOnly() {
    peripheral_manager_shutdown();
    mem_destroy();
    current_apple2_type = saved_type;
    cpu_set_active_context(saved_cpu);
  }

  GamePortOnly(const GamePortOnly&) = delete;
  auto operator=(const GamePortOnly&) -> GamePortOnly& = delete;
  GamePortOnly(GamePortOnly&&) = delete;
  auto operator=(GamePortOnly&&) -> GamePortOnly& = delete;

  static auto settle() -> void { peripheral_manager_think(0); }

  static auto pushbutton(uint8_t line) -> int {
    settle();
    const auto addr = static_cast<uint16_t>(addr_switch0 + line);
    return (io_map_dispatch(0, addr, 0, 0, 0) & switch_bit) != 0 ? 1 : 0;
  }
};

}  // namespace

TEST_CASE(
    "A keypad tap and re-press inside one SDL pump reach the game port as "
    "down, up, down across three slices") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  REQUIRE(SDL_Init(SDL_INIT_JOYSTICK));

  GamePortOnly machine;
  save(cfg_joy_type1, 2);
  save(cfg_joy_type2, 0);
  joy_frontend_initialize();
  CHECK(GamePortOnly::pushbutton(0) == 0);

  // Three edges with no slice between them: the press goes at once, the
  // release and the second press wait their turn.
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, true, false));
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, false, false));
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, true, false));
  CHECK(GamePortOnly::pushbutton(0) == 1);

  // The first slice after the press still shows it: a release the same
  // slice as its press would be invisible to the program.
  joy_frontend_update();
  CHECK(GamePortOnly::pushbutton(0) == 1);

  joy_frontend_update();
  CHECK(GamePortOnly::pushbutton(0) == 0);

  joy_frontend_update();
  CHECK(GamePortOnly::pushbutton(0) == 1);

  joy_frontend_update();
  CHECK(GamePortOnly::pushbutton(0) == 1);

  // A release that arrives with the queue empty and a slice behind it goes
  // at once.
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, false, false));
  CHECK(GamePortOnly::pushbutton(0) == 0);
  joy_frontend_update();

  // A release still queued at shutdown is delivered by it, so no session
  // leaves a button held.
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, true, false));
  CHECK(joy_frontend_process_key(SDLK_KP_0, false, false, false));
  CHECK(GamePortOnly::pushbutton(0) == 1);
  joy_frontend_shutdown();
  CHECK(GamePortOnly::pushbutton(0) == 0);

  SDL_Quit();
}
#endif

namespace {

constexpr uint16_t mouse_program_start = 0x0300;

#ifdef ENABLE_PERIPHERAL_JOYSTICK
constexpr uint16_t rom_pread = 0xFB1E;
constexpr uint32_t pread_cycle_cap = 4000;

// LDX #paddle; JSR $FB1E; NOP: the Monitor's PREAD answers the paddle's
// position in Y.
auto pread(uint8_t paddle) -> uint8_t {
  peripheral_manager_think(0);
  const std::array<uint8_t, 6> caller = {0xA2, paddle, 0x20, 0x1E, 0xFB, 0xEA};
  constexpr uint16_t sentinel = mouse_program_start + 5;
  TestFixtures::ScopedCore::poke(mouse_program_start, caller);
  TestFixtures::enter_at({mouse_program_start, 0, 0, 0});
  TestFixtures::step_until_pc(rom_pread, pread_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == rom_pread);
  TestFixtures::step_until_pc(sentinel, pread_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == sentinel);
  return cpu_get_registers()->y;
}
#endif

struct MouseInputMachine {
  TestFixtures::ScopedTestConfig config;
  TestFixtures::ScopedCore core;
  AppMode saved_mode;

  explicit MouseInputMachine(
      const TestFixtures::ScopedTestConfig::Description& description)
      : config(description), core(config), saved_mode(system_state.mode) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    REQUIRE(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK));
    peripheral_manager_init();
    linapple_register_peripherals();
    linapple_reset_hard();
    joy_frontend_initialize();
    mouse_frontend_initialize();
    mouse_input_release();
    system_state.mode = app_mode_running;
    frontend_state.screen_width = 560;
    frontend_state.screen_height = 384;
    window_resized = false;
    buttondown = -1;
    SDL_SetModState(SDL_KMOD_NONE);
  }

  ~MouseInputMachine() {
    SDL_SetModState(SDL_KMOD_NONE);
    mouse_input_release();
    window_resized = false;
    buttondown = -1;
    system_state.mode = saved_mode;
    joy_frontend_shutdown();
    SDL_Quit();
  }

  MouseInputMachine(const MouseInputMachine&) = delete;
  auto operator=(const MouseInputMachine&) -> MouseInputMachine& = delete;
  MouseInputMachine(MouseInputMachine&&) = delete;
  auto operator=(MouseInputMachine&&) -> MouseInputMachine& = delete;

  static auto click(Uint8 button, bool down) -> void {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = button;
    event.button.down = down;
    sdl_handle_event(&event);
  }

  static auto move(float dx, float dy, float x, float y) -> void {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.xrel = dx;
    event.motion.yrel = dy;
    event.motion.x = x;
    event.motion.y = y;
    sdl_handle_event(&event);
  }

  static auto letterbox(int x, int y, int w, int h) -> void {
    window_resized = true;
    new_rect = SDL_Rect{x, y, w, h};
  }
};

auto mouse_as_joystick() -> TestFixtures::ScopedTestConfig::Description {
  TestFixtures::ScopedTestConfig::Description description;
  description.extras.push_back({"Configuration", "Joystick 0", "4"});
  return description;
}

}  // namespace

TEST_CASE(
    "SDL3 mouse capture: with no mouse card and no mouse-emulated joystick "
    "neither a left nor a middle click takes the pointer") {
  MouseInputMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
  CHECK_FALSE(mouse_input_consumer_present());

  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  CHECK_FALSE(mouse_input_is_captured());
  MouseInputMachine::click(SDL_BUTTON_MIDDLE, true);
  MouseInputMachine::click(SDL_BUTTON_MIDDLE, false);
  CHECK_FALSE(mouse_input_is_captured());
}

TEST_CASE(
    "SDL3 mouse capture: a mouse-emulated joystick is a consumer, so a left "
    "click captures and a Shift-click releases") {
  MouseInputMachine machine(mouse_as_joystick());
  REQUIRE_FALSE(mouse_frontend_card_present());
  REQUIRE(joy_frontend_is_mouse_emulation_active());

  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  CHECK(mouse_input_is_captured());

  SDL_SetModState(SDL_KMOD_LSHIFT);
  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  CHECK_FALSE(mouse_input_is_captured());
}

#ifdef ENABLE_PERIPHERAL_MOUSE

namespace {

constexpr uint16_t mouse_indirect_jump = 0x0320;
constexpr uint16_t mouse_entry_table = 0x12;
constexpr int mouse_entry_set_mouse = 0;
constexpr int mouse_entry_read_mouse = 2;
constexpr uint32_t mouse_firmware_cycle_cap = 200000;

// The table at $Cn12 holds the low bytes of the entries, so every call goes
// through it indirectly: LDA $Cn12+k / STA $07 / LDA #$Cn / STA $08 / LDA #a
// / LDX #$Cn / LDY #$n0 / JSR $0320, with JMP ($0007) at $0320, then a spin.
auto call_mouse_firmware(int slot, int entry, uint8_t a) -> void {
  const auto page = static_cast<uint8_t>(0xC0 + slot);
  const auto table =
      static_cast<uint16_t>((page << 8) + mouse_entry_table + entry);
  std::vector<uint8_t> program = {
      0xAD,
      static_cast<uint8_t>(table & 0xFF),
      static_cast<uint8_t>(table >> 8),
      0x85,
      0x07,
      0xA9,
      page,
      0x85,
      0x08,
      0xA9,
      a,
      0xA2,
      page,
      0xA0,
      static_cast<uint8_t>(slot << 4),
      0x20,
      static_cast<uint8_t>(mouse_indirect_jump & 0xFF),
      static_cast<uint8_t>(mouse_indirect_jump >> 8),
  };
  const auto spin = static_cast<uint16_t>(mouse_program_start + program.size());
  program.push_back(0x4C);
  program.push_back(static_cast<uint8_t>(spin & 0xFF));
  program.push_back(static_cast<uint8_t>(spin >> 8));
  TestFixtures::ScopedCore::poke(mouse_program_start, program.data(),
                                 program.size());
  const std::array<uint8_t, 3> jump = {0x6C, 0x07, 0x00};
  TestFixtures::ScopedCore::poke(mouse_indirect_jump, jump);
  TestFixtures::enter_at({mouse_program_start, 0, 0, 0});
  TestFixtures::step_until_pc(spin, mouse_firmware_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == spin);
}

// READMOUSE through the table, then the slot's X holes (manual p. 44).
auto read_mouse_x(int slot) -> int16_t {
  peripheral_manager_think(0);
  call_mouse_firmware(slot, mouse_entry_read_mouse, 0);
  const auto n = static_cast<uint16_t>(slot);
  return static_cast<int16_t>(mem[0x478 + n] | (mem[0x578 + n] << 8));
}

auto mouse_in_slot_4() -> TestFixtures::ScopedTestConfig::Description {
  TestFixtures::ScopedTestConfig::Description description;
  description.slots[3] = "Mouse Interface";
  return description;
}

}  // namespace

TEST_CASE(
    "SDL3 mouse capture: with a mouse card in slot 4 the first left click "
    "captures, a toolbar key or a pause refuses it, the middle button "
    "toggles, and Shift- or Ctrl-click releases") {
  MouseInputMachine machine(mouse_in_slot_4());
  REQUIRE(mouse_frontend_card_slot() == 4);

  SUBCASE("the first left click captures and is swallowed") {
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    CHECK(mouse_input_is_captured());
    SDL_SetModState(SDL_KMOD_LSHIFT);
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    CHECK_FALSE(mouse_input_is_captured());
  }

  SUBCASE("Ctrl-click releases too") {
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    REQUIRE(mouse_input_is_captured());
    SDL_SetModState(SDL_KMOD_LCTRL);
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    CHECK_FALSE(mouse_input_is_captured());
  }

  SUBCASE("a left click while a toolbar key is held is ignored") {
    buttondown = btn_help;
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    CHECK_FALSE(mouse_input_is_captured());
  }

  SUBCASE("a left click while paused captures nothing") {
    system_state.mode = app_mode_paused;
    MouseInputMachine::click(SDL_BUTTON_LEFT, true);
    MouseInputMachine::click(SDL_BUTTON_LEFT, false);
    CHECK_FALSE(mouse_input_is_captured());
  }

  SUBCASE("the middle button captures and releases in turn") {
    MouseInputMachine::click(SDL_BUTTON_MIDDLE, true);
    MouseInputMachine::click(SDL_BUTTON_MIDDLE, false);
    CHECK(mouse_input_is_captured());
    MouseInputMachine::click(SDL_BUTTON_MIDDLE, true);
    MouseInputMachine::click(SDL_BUTTON_MIDDLE, false);
    CHECK_FALSE(mouse_input_is_captured());
  }
}

TEST_CASE(
    "SDL3 mouse capture: Mouse Capture = 0 refuses the left and the middle "
    "click even with a card present") {
  TestFixtures::ScopedTestConfig::Description description = mouse_in_slot_4();
  description.extras.push_back({"Configuration", "Mouse Capture", "0"});
  MouseInputMachine machine(description);
  REQUIRE(mouse_frontend_card_present());
  REQUIRE_FALSE(mouse_frontend_capture_enabled());

  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  CHECK_FALSE(mouse_input_is_captured());
  MouseInputMachine::click(SDL_BUTTON_MIDDLE, true);
  MouseInputMachine::click(SDL_BUTTON_MIDDLE, false);
  CHECK_FALSE(mouse_input_is_captured());
}

TEST_CASE(
    "SDL3 mouse motion: a captured motion event reaches the card as counts "
    "scaled to the picture the frame draws, letterboxed or not") {
  MouseInputMachine machine(mouse_in_slot_4());
  call_mouse_firmware(4, mouse_entry_set_mouse, 0x01);
  REQUIRE(read_mouse_x(4) == 0);

  MouseInputMachine::move(2.0F, 0.0F, 2.0F, 0.0F);
  CHECK(read_mouse_x(4) == 0);

  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  REQUIRE(mouse_input_is_captured());

  MouseInputMachine::move(2.0F, 0.0F, 4.0F, 0.0F);
  CHECK(read_mouse_x(4) == 1);

  MouseInputMachine::letterbox(280, 0, 560, 384);
  MouseInputMachine::move(2.0F, 0.0F, 286.0F, 0.0F);
  CHECK(read_mouse_x(4) == 2);

  MouseInputMachine::letterbox(0, 0, 1120, 768);
  MouseInputMachine::move(4.0F, 0.0F, 12.0F, 0.0F);
  CHECK(read_mouse_x(4) == 3);
  MouseInputMachine::move(2.0F, 0.0F, 14.0F, 0.0F);
  CHECK(read_mouse_x(4) == 3);
}
#endif

#ifdef ENABLE_PERIPHERAL_JOYSTICK
TEST_CASE(
    "SDL3 mouse motion: the joystick-as-mouse path maps the picture, not the "
    "window, so the picture's centre reads 128 in a letterbox and at any "
    "zoom") {
  MouseInputMachine machine(mouse_as_joystick());
  MouseInputMachine::click(SDL_BUTTON_LEFT, true);
  MouseInputMachine::click(SDL_BUTTON_LEFT, false);
  REQUIRE(mouse_input_is_captured());

  MouseInputMachine::move(0.0F, 0.0F, 280.0F, 192.0F);
  CHECK(pread(0) == 128);
  CHECK(pread(1) == 128);

  MouseInputMachine::letterbox(280, 0, 560, 384);
  MouseInputMachine::move(0.0F, 0.0F, 560.0F, 192.0F);
  CHECK(pread(0) == 128);
  CHECK(pread(1) == 128);

  MouseInputMachine::letterbox(0, 0, 1120, 768);
  MouseInputMachine::move(0.0F, 0.0F, 560.0F, 384.0F);
  CHECK(pread(0) == 128);
  CHECK(pread(1) == 128);
}
#endif

#ifdef ENABLE_PERIPHERAL_KEYBOARD

namespace {

constexpr uint16_t addr_keyboard_data = 0xC000;
constexpr uint16_t addr_keyboard_strobe = 0xC010;
constexpr uint16_t addr_pushbutton0 = 0xC061;
constexpr uint8_t bit7 = 0x80;
constexpr uint16_t spin_address = 0x0300;
constexpr uint16_t probe_address = 0x0200;
constexpr uint16_t probe_result = 0x0010;
constexpr uint32_t probe_cycle_cap = 1000;
constexpr uint32_t ntsc_frame_cycles = 17030;
// A II Plus REPT period is 68,032 cycles, four frames: ten frames hold two and
// fall short of the //e's 32-frame repeat delay.
constexpr uint32_t rept_frames = 10;

// The model is process-wide and a harness-built machine leaves it behind.
struct Model {
  Apple2Type saved = current_apple2_type;
  explicit Model(Apple2Type type) { current_apple2_type = type; }
  ~Model() { current_apple2_type = saved; }
  Model(const Model&) = delete;
  auto operator=(const Model&) -> Model& = delete;
  Model(Model&&) = delete;
  auto operator=(Model&&) -> Model& = delete;
};

struct KeyMachine {
  Model model;
  TestFixtures::ScopedTestConfig config;
  TestFixtures::ScopedCore core;
  AppMode saved_mode;

  explicit KeyMachine(
      const TestFixtures::ScopedTestConfig::Description& description,
      Apple2Type type = A2TYPE_APPLE2EENHANCED)
      : model(type),
        config(description),
        core(config),
        saved_mode(system_state.mode) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    REQUIRE(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK));
    peripheral_manager_init();
    linapple_register_peripherals();
    linapple_reset_hard();
    joy_frontend_initialize();
    keyboard_set_caps(true);
    keyboard_set_caps_mode(caps_mode_host);
    keyboard_set_mapping_mode(kbd_mode_symbolic);
    keyboard_set_layout(keyboard_layout_us);
    linapple_set_rocker_switch(false);
    frontend_update_keyboard_mapping();
    system_state.mode = app_mode_running;
    buttondown = -1;
    SDL_SetModState(SDL_KMOD_NONE);
    LinappleFrontendCallbacks cb{};
    cb.abi_version = linapple_frontend_abi_version;
    cb.struct_size = sizeof(cb);
    cb.capabilities = linapple_frontend_cap_status;
    cb.on_status_refresh = [](void*, uint32_t reasons) {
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
    };
    linapple_register_frontend_callbacks(&cb);
    settle();
  }

  ~KeyMachine() {
    linapple_register_frontend_callbacks(nullptr);
    keyboard_release_host_modifiers();
    settle();
    Configuration::instance().data.erase("Keyboard.Custom");
    keyboard_apply_custom_mappings();
    keyboard_set_caps(true);
    keyboard_set_caps_mode(caps_mode_host);
    SDL_SetModState(SDL_KMOD_NONE);
    buttondown = -1;
    system_state.mode = saved_mode;
    joy_frontend_shutdown();
    SDL_Quit();
  }

  KeyMachine(const KeyMachine&) = delete;
  auto operator=(const KeyMachine&) -> KeyMachine& = delete;
  KeyMachine(KeyMachine&&) = delete;
  auto operator=(KeyMachine&&) -> KeyMachine& = delete;

  // A think drains the command queue, as a running machine does once a frame.
  static auto settle() -> void { peripheral_manager_think(0); }

  static auto key(SDL_Scancode scancode, SDL_Keycode keycode, SDL_Keymod mod,
                  bool down) -> void {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.key = keycode;
    event.key.mod = mod;
    event.key.down = down;
    sdl_handle_event(&event);
    settle();
  }

  static auto focus(bool gained) -> void {
    SDL_Event event{};
    event.type =
        gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    sdl_handle_event(&event);
    settle();
  }

  static auto joystick_device(bool added) -> void {
    SDL_Event event{};
    event.type = added ? SDL_EVENT_JOYSTICK_ADDED : SDL_EVENT_JOYSTICK_REMOVED;
    sdl_handle_event(&event);
    settle();
  }

  static auto latch() -> uint8_t {
    return io_map_dispatch(0, addr_keyboard_data, 0, 0, 0);
  }

  static auto any_key_down() -> bool {
    return (io_map_dispatch(0, addr_keyboard_strobe, 0, 0, 0) & bit7) != 0;
  }

  // A read of $C010 clears the strobe on every model.
  static auto clear_strobe() -> void {
    (void)io_map_dispatch(0, addr_keyboard_strobe, 0, 0, 0);
  }

  static auto pushbutton(uint8_t line) -> int {
    const auto addr = static_cast<uint16_t>(addr_pushbutton0 + line);
    return (io_map_dispatch(0, addr, 0, 0, 0) & bit7) != 0 ? 1 : 0;
  }

  // The 6502 spins at $0300 while frames run, so no firmware reads the
  // keyboard behind the test's back.
  static auto run_frames(uint32_t count) -> void {
    const std::array<uint8_t, 3> spin = {0x4C, 0x00, 0x03};
    TestFixtures::ScopedCore::poke(spin_address, spin);
    TestFixtures::enter_at({spin_address, 0, 0, 0});
    for (uint32_t i = 0; i < count; ++i) {
      linapple_run_frame(ntsc_frame_cycles);
    }
  }

  // After frames a direct dispatch would hand the bus bridge a stale cycle
  // count, so the 6502 reads the keyboard itself: LDA $C000 / STA $10 / NOP,
  // or BIT $C010 / NOP.
  static auto stepped_latch() -> uint8_t {
    const std::array<uint8_t, 6> probe = {0xAD, 0x00, 0xC0, 0x85, 0x10, 0xEA};
    TestFixtures::ScopedCore::poke(probe_address, probe);
    TestFixtures::enter_at({probe_address, 0, 0, 0});
    TestFixtures::step_until_pc(probe_address + 5, probe_cycle_cap);
    REQUIRE(cpu_get_registers()->pc == probe_address + 5);
    return *mem_get_main_ptr(probe_result);
  }

  static auto stepped_clear_strobe() -> void {
    const std::array<uint8_t, 4> probe = {0x2C, 0x10, 0xC0, 0xEA};
    TestFixtures::ScopedCore::poke(probe_address, probe);
    TestFixtures::enter_at({probe_address, 0, 0, 0});
    TestFixtures::step_until_pc(probe_address + 3, probe_cycle_cap);
    REQUIRE(cpu_get_registers()->pc == probe_address + 3);
  }
};

auto custom_switches(TestFixtures::ScopedTestConfig::MachineType model)
    -> TestFixtures::ScopedTestConfig::Description {
  TestFixtures::ScopedTestConfig::Description description;
  description.machine_type = model;
  description.extras.push_back({"Keyboard.Custom", "Tab", "OpenApple"});
  description.extras.push_back({"Keyboard.Custom", "Grave", "Rept"});
  return description;
}

}  // namespace

TEST_CASE(
    "SDL3 keys: A types $C1 with caps on and $E1 with it off, Left Alt is "
    "Open Apple and Right Alt Solid Apple, and a focus loss lets go of the key "
    "and the switch") {
  KeyMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
  REQUIRE(keyboard_get_caps());
  REQUIRE_FALSE(KeyMachine::any_key_down());

  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  CHECK(KeyMachine::latch() == 0xC1);
  CHECK(KeyMachine::any_key_down());
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  CHECK_FALSE(KeyMachine::any_key_down());
  KeyMachine::clear_strobe();

  keyboard_set_caps(false);
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  CHECK(KeyMachine::latch() == 0xE1);
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  KeyMachine::clear_strobe();

  CHECK(KeyMachine::pushbutton(0) == 0);
  CHECK(KeyMachine::pushbutton(1) == 0);
  KeyMachine::key(SDL_SCANCODE_LALT, SDLK_LALT, SDL_KMOD_LALT, true);
  CHECK(KeyMachine::pushbutton(0) == 1);
  CHECK(KeyMachine::pushbutton(1) == 0);
  KeyMachine::key(SDL_SCANCODE_LALT, SDLK_LALT, SDL_KMOD_NONE, false);
  CHECK(KeyMachine::pushbutton(0) == 0);
  KeyMachine::key(SDL_SCANCODE_RALT, SDLK_RALT, SDL_KMOD_RALT, true);
  CHECK(KeyMachine::pushbutton(0) == 0);
  CHECK(KeyMachine::pushbutton(1) == 1);
  KeyMachine::key(SDL_SCANCODE_RALT, SDLK_RALT, SDL_KMOD_NONE, false);
  CHECK(KeyMachine::pushbutton(1) == 0);
  // An Alt key is a switch, not a matrix key.
  CHECK_FALSE(KeyMachine::any_key_down());

  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  KeyMachine::key(SDL_SCANCODE_LALT, SDLK_LALT, SDL_KMOD_LALT, true);
  REQUIRE(KeyMachine::any_key_down());
  REQUIRE(KeyMachine::pushbutton(0) == 1);
  KeyMachine::focus(false);
  CHECK_FALSE(KeyMachine::any_key_down());
  CHECK(KeyMachine::pushbutton(0) == 0);
  // The releases the window manager ate change nothing when they arrive.
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  KeyMachine::key(SDL_SCANCODE_LALT, SDLK_LALT, SDL_KMOD_NONE, false);
  CHECK_FALSE(KeyMachine::any_key_down());
  CHECK(KeyMachine::pushbutton(0) == 0);
}

TEST_CASE(
    "SDL3 keys: the keypad's Enter types $8D like Return, in symbolic and in "
    "positional mode, and lets go when released") {
  KeyMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
  REQUIRE_FALSE(KeyMachine::any_key_down());

  KeyMachine::key(SDL_SCANCODE_KP_ENTER, SDLK_KP_ENTER, SDL_KMOD_NONE, true);
  CHECK(KeyMachine::latch() == 0x8D);
  CHECK(KeyMachine::any_key_down());
  KeyMachine::key(SDL_SCANCODE_KP_ENTER, SDLK_KP_ENTER, SDL_KMOD_NONE, false);
  CHECK_FALSE(KeyMachine::any_key_down());

  // Another key in the latch, so the next $8D is a new one.
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  KeyMachine::clear_strobe();
  REQUIRE(KeyMachine::latch() == 0x41);

  keyboard_set_mapping_mode(kbd_mode_positional);
  KeyMachine::key(SDL_SCANCODE_KP_ENTER, SDLK_KP_ENTER, SDL_KMOD_NONE, true);
  CHECK(KeyMachine::latch() == 0x8D);
  KeyMachine::key(SDL_SCANCODE_KP_ENTER, SDLK_KP_ENTER, SDL_KMOD_NONE, false);
  CHECK_FALSE(KeyMachine::any_key_down());
}

TEST_CASE(
    "SDL3 keys: a custom Tab is Open Apple and types nothing, and a custom "
    "Grave is the REPT key, which repeats a held key on a II Plus and does "
    "nothing on a //e") {
  using TestConfig = TestFixtures::ScopedTestConfig;

  SUBCASE("Enhanced //e") {
    KeyMachine machine(custom_switches(TestConfig::machine_apple2e_enhanced));
    KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
    REQUIRE(KeyMachine::latch() == 0xC1);
    KeyMachine::clear_strobe();

    KeyMachine::key(SDL_SCANCODE_TAB, SDLK_TAB, SDL_KMOD_NONE, true);
    CHECK(KeyMachine::pushbutton(0) == 1);
    CHECK(KeyMachine::latch() == 0x41);
    KeyMachine::key(SDL_SCANCODE_TAB, SDLK_TAB, SDL_KMOD_NONE, false);
    CHECK(KeyMachine::pushbutton(0) == 0);

    KeyMachine::key(SDL_SCANCODE_GRAVE, SDLK_GRAVE, SDL_KMOD_NONE, true);
    CHECK(KeyMachine::latch() == 0x41);
    KeyMachine::run_frames(rept_frames);
    CHECK(KeyMachine::stepped_latch() == 0x41);
    KeyMachine::key(SDL_SCANCODE_GRAVE, SDLK_GRAVE, SDL_KMOD_NONE, false);
    KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  }

  SUBCASE("II Plus") {
    KeyMachine machine(custom_switches(TestConfig::machine_apple2_plus),
                       A2TYPE_APPLE2PLUS);
    KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
    REQUIRE(KeyMachine::latch() == 0xC1);
    KeyMachine::clear_strobe();
    REQUIRE((KeyMachine::latch() & bit7) == 0);

    // The first REPT strobe comes one period after the press, so the press
    // itself latches nothing.
    KeyMachine::key(SDL_SCANCODE_GRAVE, SDLK_GRAVE, SDL_KMOD_NONE, true);
    CHECK(KeyMachine::latch() == 0x41);
    KeyMachine::run_frames(rept_frames);
    CHECK(KeyMachine::stepped_latch() == 0xC1);

    KeyMachine::stepped_clear_strobe();
    KeyMachine::key(SDL_SCANCODE_GRAVE, SDLK_GRAVE, SDL_KMOD_NONE, false);
    KeyMachine::run_frames(rept_frames);
    CHECK(KeyMachine::stepped_latch() == 0x41);
    KeyMachine::key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  }
}

TEST_CASE(
    "SDL3 keys: in host mode caps follows the host's lock state on focus gain "
    "and at the key's edges, and in emulated mode a press toggles it") {
  KeyMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
  REQUIRE(keyboard_get_caps_mode() == caps_mode_host);

  keyboard_set_caps(false);
  SDL_SetModState(SDL_KMOD_CAPS);
  KeyMachine::focus(true);
  CHECK(keyboard_get_caps());
  SDL_SetModState(SDL_KMOD_NONE);
  KeyMachine::focus(true);
  CHECK_FALSE(keyboard_get_caps());

  // SDL reports the lock's new state in the event's modifiers.
  KeyMachine::key(SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK, SDL_KMOD_CAPS, true);
  CHECK(keyboard_get_caps());
  KeyMachine::key(SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK, SDL_KMOD_NONE, false);
  CHECK_FALSE(keyboard_get_caps());

  keyboard_set_caps_mode(caps_mode_emulated);
  KeyMachine::key(SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK, SDL_KMOD_NONE, true);
  CHECK(keyboard_get_caps());
  KeyMachine::key(SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK, SDL_KMOD_NONE, false);
  CHECK(keyboard_get_caps());
  KeyMachine::key(SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK, SDL_KMOD_NONE, true);
  CHECK_FALSE(keyboard_get_caps());
  // The host's lock state is not the emulated key's business.
  SDL_SetModState(SDL_KMOD_CAPS);
  KeyMachine::focus(true);
  CHECK_FALSE(keyboard_get_caps());
}

TEST_CASE(
    "SDL3 keys: a configured second joystick that is not plugged in leaves "
    "PB2 open at rest and after a joystick added and removed event") {
  TestFixtures::ScopedTestConfig::Description description =
      TestFixtures::ScopedTestConfig::enhanced_2e_only();
  description.extras.push_back({"Configuration", "Joystick 1", "1"});
  KeyMachine machine(description);
  CHECK(KeyMachine::pushbutton(0) == 0);
  CHECK(KeyMachine::pushbutton(1) == 0);
  CHECK(KeyMachine::pushbutton(2) == 1);
  KeyMachine::joystick_device(true);
  CHECK(KeyMachine::pushbutton(2) == 1);
  KeyMachine::joystick_device(false);
  CHECK(KeyMachine::pushbutton(2) == 1);
  CHECK(KeyMachine::pushbutton(0) == 0);
}

TEST_CASE(
    "SDL3 keys: Alt+1 with the shipped quick-save modifier names a snapshot "
    "slot and reaches no card") {
  KeyMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
  KeyMachine::key(SDL_SCANCODE_1, SDLK_1, SDL_KMOD_LALT, true);
  CHECK((KeyMachine::latch() & bit7) == 0);
  CHECK_FALSE(KeyMachine::any_key_down());
  CHECK(std::string(save_state_get_filename()).find("SaveState1.aws") !=
        std::string::npos);
  KeyMachine::key(SDL_SCANCODE_1, SDLK_1, SDL_KMOD_LALT, false);
  CHECK_FALSE(KeyMachine::any_key_down());
}

#endif

#ifdef ENABLE_PERIPHERAL_HARDDISK

namespace {

constexpr int harddisk_test_slot = 5;
constexpr const char* harddisk_image_key = "Harddisk Image 1";

auto harddisk_in_slot_5() -> TestFixtures::ScopedTestConfig::Description {
  TestFixtures::ScopedTestConfig::Description description;
  description.slots[harddisk_test_slot - 1] = "Harddisk";
  return description;
}

auto harddisk_status() -> HarddiskStatus {
  HarddiskStatus out{};
  size_t size = sizeof(out);
  REQUIRE(peripheral_query(harddisk_test_slot, harddisk_query_status, &out,
                           &size) == peripheral_ok);
  return out;
}

auto harddisk_saved_key() -> std::string {
  return Configuration::instance().get_string("Preferences",
                                              harddisk_image_key);
}

constexpr uint16_t harddisk_io_base = 0xC080 + (harddisk_test_slot << 4);

// READ block 1 through the registers, as the firmware drives them.
auto harddisk_read_block_1() -> void {
  io_map_dispatch(0, harddisk_io_base + 1, 1, harddisk_test_slot << 4, 0);
  io_map_dispatch(0, harddisk_io_base + 2, 1, 0x01, 0);
  io_map_dispatch(0, harddisk_io_base + 3, 1, 0x00, 0);
  io_map_dispatch(0, harddisk_io_base + 0, 1, 0x01, 0);
  REQUIRE(io_map_dispatch(0, harddisk_io_base + 0, 0, 0, 0) == 0x00);
}

auto harddisk_drain_data_port() -> void {
  for (int i = 0; i < 512; ++i) {
    io_map_dispatch(0, harddisk_io_base + 4, 0, 0, 0);
  }
}

constexpr char lamp_base = 1;
constexpr int lamp_harddisk = 2;

}  // namespace

TEST_CASE(
    "SDL3 hard disk: Ctrl+Shift+F3 ejects drive 1 of the card wherever the "
    "manager finds it and the key is persisted empty; with no card the "
    "chooser does not open and the log says so") {
  SUBCASE("the card in slot 5") {
    KeyMachine machine(harddisk_in_slot_5());
    harddisk_frontend_initialize();
    REQUIRE(harddisk_frontend_slot() == harddisk_test_slot);
    const auto image = TestFixtures::create_ephemeral("minimal-block.hdv");
    REQUIRE(harddisk_frontend_insert(0, image.c_str(), false) == 0);
    REQUIRE(harddisk_status().drive0_loaded == 1);
    REQUIRE(harddisk_saved_key() == image.path());

    const SDL_Keymod chord = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;
    KeyMachine::key(SDL_SCANCODE_F3, SDLK_F3, chord, true);
    KeyMachine::key(SDL_SCANCODE_F3, SDLK_F3, chord, false);
    CHECK(harddisk_status().drive0_loaded == 0);
    CHECK(harddisk_saved_key().empty());
  }

  SUBCASE("no card anywhere") {
    KeyMachine machine(TestFixtures::ScopedTestConfig::enhanced_2e_only());
    harddisk_frontend_initialize();
    REQUIRE(harddisk_frontend_slot() == harddisk_frontend_no_card);
    TestFixtures::ScopedLogCapture log;
    KeyMachine::key(SDL_SCANCODE_F3, SDLK_F3, SDL_KMOD_SHIFT, true);
    KeyMachine::key(SDL_SCANCODE_F3, SDLK_F3, SDL_KMOD_SHIFT, false);
    CHECK(log.count_containing("no hard disk is installed") == 1);
  }
}

TEST_CASE(
    "SDL3 hard disk: the lamp lights on the frame after a read, shows prot "
    "for a loaded protected drive, and goes out once the hold has run") {
  KeyMachine machine(harddisk_in_slot_5());
  harddisk_frontend_initialize();
  REQUIRE(harddisk_frontend_slot() == harddisk_test_slot);
  const auto image = TestFixtures::create_ephemeral("minimal-block.hdv");
  REQUIRE(harddisk_frontend_insert(0, image.c_str(), false) == 0);
  frame_refresh_status(draw_leds);
  REQUIRE(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_off);

  harddisk_read_block_1();
  harddisk_drain_data_port();
  frame_refresh();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_read);
  CHECK(status_cycle == show_cycles);

  // Nothing happened, so the frame leaves the lamp as it was.
  frame_refresh();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_read);

  status_cycle = 0;
  frame_refresh();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_off);

  HarddiskSetProtectCmd protect{};
  protect.drive = harddisk_drive_0;
  protect.write_protected = 1;
  REQUIRE(peripheral_command(harddisk_test_slot, harddisk_cmd_set_protect,
                             &protect, sizeof(protect)) == peripheral_ok);
  KeyMachine::settle();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_prot);

  harddisk_read_block_1();
  harddisk_drain_data_port();
  frame_refresh();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_read);
  status_cycle = 0;
  frame_refresh();
  CHECK(frame_status_led(lamp_harddisk) == lamp_base + harddisk_status_prot);
}

#endif

namespace {

struct ScopedCwd {
  std::array<char, 4096> prev{};
  bool valid = false;

  explicit ScopedCwd(const std::string& target) {
    if (getcwd(prev.data(), prev.size()) != nullptr) {
      valid = (chdir(target.c_str()) == 0);
    }
  }
  ~ScopedCwd() {
    if (valid && chdir(prev.data()) != 0) {
      // Best-effort restore during test teardown.
    }
  }
  ScopedCwd(const ScopedCwd&) = delete;
  auto operator=(const ScopedCwd&) -> ScopedCwd& = delete;
};

}  // namespace

TEST_CASE("SDL3 Frontend Screenshot and Mode Transitions") {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  REQUIRE(SDL_Init(SDL_INIT_VIDEO));
  REQUIRE(asset_init());

  const TestFixtures::ScopedTempDir temp_dir("linapple_sdl3_bmp_");
  const ScopedCwd cwd(temp_dir.path());
  REQUIRE(cwd.valid);

  frontend_state.screen_width = 1120;
  frontend_state.screen_height = 768;
  system_state.mode = app_mode_running;
  REQUIRE(frame_create_window() == 0);

  uint32_t* output = video_get_output_buffer();
  REQUIRE(output != nullptr);
  output[0] = 0x00FF0000;
  output[559] = 0x0000FF00;

  frame_ready = true;
  draw_frame_window();
  frame_refresh();  // Repeated refresh without intervening draw_frame_window

  // F8 screenshot saves a valid BMP in the ephemeral working directory.
  process_button_click(btn_setup, 0);
  SdlSurfacePtr loaded(SDL_LoadBMP("linapple      1.bmp"));
  REQUIRE(loaded != nullptr);
  CHECK(loaded->w == 1120);
  CHECK(loaded->h == 768);

  // Transition running -> debug -> running cleanly.
  system_state.mode = app_mode_debug;
  frame_ready = true;
  draw_frame_window();
  system_state.mode = app_mode_running;
  frame_ready = true;
  draw_frame_window();
  // With a software renderer the frontend draws into the window surface and
  // has no renderer.
  SDL_Surface* shown =
      renderer == nullptr ? SDL_GetWindowSurface(window.get()) : screen.get();
  REQUIRE(shown != nullptr);
  const auto* screen_pixels = reinterpret_cast<const uint32_t*>(shown->pixels);
  CHECK(screen_pixels[0] == 0x00FF0000);

  frame_destroy_window();
  asset_quit();
  SDL_Quit();
}

#ifdef ENABLE_PERIPHERAL_JOYSTICK
namespace {

// SDL initialised for one test case, and quit however the case ends.
struct SdlSession {
  explicit SdlSession(Uint32 flags) { REQUIRE(SDL_Init(flags)); }
  ~SdlSession() { SDL_Quit(); }
  SdlSession(const SdlSession&) = delete;
  auto operator=(const SdlSession&) -> SdlSession& = delete;
  SdlSession(SdlSession&&) = delete;
  auto operator=(SdlSession&&) -> SdlSession& = delete;
};

// A virtual joystick (two axes, two buttons, hats as asked), attached for
// one test case and detached however it ends.
struct VirtualAttachment {
  SDL_JoystickID id = 0;

  explicit VirtualAttachment(int hats) {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = 2;
    desc.nbuttons = 2;
    desc.nhats = static_cast<Uint16>(hats);
    id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);
  }
  ~VirtualAttachment() { CHECK(SDL_DetachVirtualJoystick(id)); }
  VirtualAttachment(const VirtualAttachment&) = delete;
  auto operator=(const VirtualAttachment&) -> VirtualAttachment& = delete;
  VirtualAttachment(VirtualAttachment&&) = delete;
  auto operator=(VirtualAttachment&&) -> VirtualAttachment& = delete;
};

// A virtual pad, attached and opened, with its own handle for driving it;
// closed and detached however the case ends.
struct VirtualPad {
  VirtualAttachment attachment;
  SdlJoystickPtr handle;

  explicit VirtualPad(int hats) : attachment(hats) {
    handle.reset(SDL_OpenJoystick(attachment.id));
    REQUIRE(handle != nullptr);
  }
  ~VirtualPad() = default;
  VirtualPad(const VirtualPad&) = delete;
  auto operator=(const VirtualPad&) -> VirtualPad& = delete;
  VirtualPad(VirtualPad&&) = delete;
  auto operator=(VirtualPad&&) -> VirtualPad& = delete;

  auto axis(int n, Sint16 value) const -> void {
    REQUIRE(SDL_SetJoystickVirtualAxis(handle.get(), n, value));
  }
  auto hat(Uint8 value) const -> void {
    REQUIRE(SDL_SetJoystickVirtualHat(handle.get(), 0, value));
  }
};

constexpr uint16_t pad_program_start = 0x0300;
constexpr uint16_t pad_rom_pread = 0xFB1E;
constexpr uint32_t pad_pread_cycle_cap = 10000;

// LDA #$20; JSR $FCA8; LDX #paddle; JSR $FB1E; NOP: the Monitor's WAIT for
// about 3,000 cycles first, so every paddle timer a previous read started
// has run out (the longest pulse is 2,829), as a program reading both
// paddles must; then its PREAD answers the paddle's position in Y.
auto pad_pread(uint8_t paddle) -> uint8_t {
  peripheral_manager_think(0);
  const std::array<uint8_t, 11> caller = {0xA9,   0x20, 0x20, 0xA8, 0xFC, 0xA2,
                                          paddle, 0x20, 0x1E, 0xFB, 0xEA};
  constexpr uint16_t sentinel = pad_program_start + 10;
  TestFixtures::ScopedCore::poke(pad_program_start, caller);
  TestFixtures::enter_at({pad_program_start, 0, 0, 0});
  TestFixtures::step_until_pc(pad_rom_pread, pad_pread_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == pad_rom_pread);
  TestFixtures::step_until_pc(sentinel, pad_pread_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == sentinel);
  return cpu_get_registers()->y;
}

// How many joysticks SDL sees: only the test's own virtual pads, or the
// readings would depend on what is plugged into the machine.
auto joystick_count() -> int {
  int count = 0;
  const std::unique_ptr<SDL_JoystickID, decltype(&SDL_free)> ids(
      SDL_GetJoysticks(&count), &SDL_free);
  return count;
}

// Joysticks 0 and 1 are the first and second SDL joysticks.
auto pads_as_joysticks() -> TestFixtures::ScopedTestConfig::Description {
  TestFixtures::ScopedTestConfig::Description description;
  description.extras.push_back({"Configuration", "Joystick 0", "1"});
  description.extras.push_back({"Configuration", "Joystick 0 Index", "0"});
  description.extras.push_back({"Configuration", "Joystick 0 Axis 0", "0"});
  description.extras.push_back({"Configuration", "Joystick 0 Axis 1", "1"});
  description.extras.push_back({"Configuration", "Joystick 1", "1"});
  description.extras.push_back({"Configuration", "Joystick 1 Index", "1"});
  description.extras.push_back({"Configuration", "Joystick 1 Axis 0", "0"});
  description.extras.push_back({"Configuration", "Joystick 1 Axis 1", "1"});
  return description;
}

// The machine, SDL, two virtual pads with a d-pad each, and the joystick
// frontend, in that order, torn down in reverse.

struct PadMachine {
  TestFixtures::ScopedTestConfig config;
  TestFixtures::ScopedCore core;
  SdlSession sdl;
  VirtualPad pad;
  VirtualPad pad2;

  PadMachine()
      : config(pads_as_joysticks()),
        core(config),
        sdl(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK),
        pad(1),
        pad2(1) {
    REQUIRE(joystick_count() == 2);
    peripheral_manager_init();
    linapple_register_peripherals();
    linapple_reset_hard();
    joy_frontend_initialize();
  }
  ~PadMachine() { joy_frontend_shutdown(); }
  PadMachine(const PadMachine&) = delete;
  auto operator=(const PadMachine&) -> PadMachine& = delete;
  PadMachine(PadMachine&&) = delete;
  auto operator=(PadMachine&&) -> PadMachine& = delete;

  // The frontend polls the pad at most every 10 ms.
  static constexpr Uint32 poll_wait_ms = 11;
  static auto poll() -> void {
    SDL_Delay(poll_wait_ms);
    joy_frontend_update();
  }
};

}  // namespace

// A pad's d-pad, through SDL's virtual joystick: every direction reaches the
// frontend as SDL's hat value.
TEST_CASE("SDL3 Frontend Reads Every Direction of a Pad's D-Pad") {
  const SdlSession sdl(SDL_INIT_JOYSTICK);
  const VirtualPad pad(1);

  const std::array<uint8_t, 9> directions{
      {SDL_HAT_CENTERED, SDL_HAT_LEFT, SDL_HAT_RIGHT, SDL_HAT_UP, SDL_HAT_DOWN,
       SDL_HAT_LEFTUP, SDL_HAT_RIGHTUP, SDL_HAT_LEFTDOWN, SDL_HAT_RIGHTDOWN}};
  for (const uint8_t direction : directions) {
    CAPTURE(static_cast<int>(direction));
    pad.hat(direction);
    sdl_compat_update_joysticks();
    CHECK(sdl_compat_get_joystick_hat(pad.handle.get(), 0) == direction);
  }
}

// No pad, or a pad without a d-pad, reads as centred, and asking doesn't set
// SDL's error (the frontend asks at every poll).
TEST_CASE("SDL3 Frontend Reads No Pad, or a Pad Without a D-Pad, as Centred") {
  const SdlSession sdl(SDL_INIT_JOYSTICK);
  SDL_ClearError();
  CHECK(sdl_compat_get_joystick_hat(nullptr, 0) == 0);
  CHECK(std::string(SDL_GetError()).empty());

  const VirtualPad pad(0);
  SDL_ClearError();
  CHECK(sdl_compat_get_joystick_hat(pad.handle.get(), 0) == 0);
  CHECK(sdl_compat_get_joystick_hat(pad.handle.get(), -1) == 0);
  CHECK(std::string(SDL_GetError()).empty());
}

// The whole path, as a game sees it: the pad through joy_frontend_update()
// to the game port, read with PREAD. The stick sits mid-way across and low
// (where square_stick would pull a full-left x's y further down, so a
// d-pad applied before it would show); a pressed d-pad axis reads full
// travel while the other axis keeps the stick's position.
TEST_CASE(
    "SDL3 Frontend Sends a Pressed D-Pad to the Game Port Over the Stick") {
  const PadMachine machine;
  constexpr Sint16 stick_x = 5632;
  constexpr Sint16 stick_y = -22528;
  machine.pad.axis(0, stick_x);
  machine.pad.axis(1, stick_y);

  constexpr uint8_t stick_pdl_x = 150;
  constexpr uint8_t stick_pdl_y = 40;
  machine.pad.hat(SDL_HAT_CENTERED);
  PadMachine::poll();
  REQUIRE(pad_pread(0) == stick_pdl_x);
  REQUIRE(pad_pread(1) == stick_pdl_y);

  machine.pad.hat(SDL_HAT_LEFT);
  PadMachine::poll();
  CHECK(pad_pread(0) == 0);
  CHECK(pad_pread(1) == stick_pdl_y);

  machine.pad.hat(SDL_HAT_LEFT | SDL_HAT_RIGHT);
  PadMachine::poll();
  CHECK(pad_pread(0) == 0);
  CHECK(pad_pread(1) == stick_pdl_y);

  machine.pad.hat(SDL_HAT_UP);
  PadMachine::poll();
  CHECK(pad_pread(0) == stick_pdl_x);
  CHECK(pad_pread(1) == 0);

  machine.pad.hat(SDL_HAT_RIGHTDOWN);
  PadMachine::poll();
  CHECK(pad_pread(0) == 255);
  CHECK(pad_pread(1) == 255);

  machine.pad.hat(SDL_HAT_CENTERED);
  PadMachine::poll();
  CHECK(pad_pread(0) == stick_pdl_x);
  CHECK(pad_pread(1) == stick_pdl_y);
}

// The second joystick's d-pad: paddles 2 and 3, without square_stick, and
// joystick 0's paddles left alone.
TEST_CASE("SDL3 Frontend Sends the Second Pad's D-Pad to Paddles 2 and 3") {
  const PadMachine machine;
  constexpr Sint16 stick_x = 5632;
  constexpr Sint16 stick_y = -22528;
  machine.pad2.axis(0, stick_x);
  machine.pad2.axis(1, stick_y);

  constexpr uint8_t stick_pdl_x = 150;
  constexpr uint8_t stick_pdl_y = 40;
  constexpr uint8_t pad_at_rest = 128;
  machine.pad2.hat(SDL_HAT_CENTERED);
  PadMachine::poll();
  REQUIRE(pad_pread(2) == stick_pdl_x);
  REQUIRE(pad_pread(3) == stick_pdl_y);
  REQUIRE(pad_pread(0) == pad_at_rest);
  REQUIRE(pad_pread(1) == pad_at_rest);

  machine.pad2.hat(SDL_HAT_LEFT);
  PadMachine::poll();
  CHECK(pad_pread(2) == 0);
  CHECK(pad_pread(3) == stick_pdl_y);
  CHECK(pad_pread(0) == pad_at_rest);
  CHECK(pad_pread(1) == pad_at_rest);

  machine.pad2.hat(SDL_HAT_RIGHTDOWN);
  PadMachine::poll();
  CHECK(pad_pread(2) == 255);
  CHECK(pad_pread(3) == 255);
}
#endif
