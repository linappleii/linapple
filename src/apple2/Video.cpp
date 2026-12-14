// SPDX-License-Identifier: GPL-2.0-only

#include "apple2/Video.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

#include "apple2/Apple2Types.h"
#include "core/Asset.h"
#include "core/LinAppleCore.h"
#include "frontends/common/VideoSurface.h"

// Unavoidable hardware architectural constraints for Apple II CRT rendering,
// NTSC/PAL timing generator, and video memory scanner
// NOLINTBEGIN(bugprone-branch-clone, bugprone-misplaced-widening-cast, bugprone-switch-missing-default-case, cppcoreguidelines-no-malloc)
static auto get_tick_count_ms() -> uint32_t {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

#include "apple2/CPU.h"
#include "apple2/Memory.h"
#include "apple2/SnapshotTypes.h"
#include "charset40.xpm"
#include "charset40_IIplus.xpm"
#include "charset40_british.xpm"
#include "charset40_french.xpm"
#include "charset40_german.xpm"
#include "frontends/common/VideoStretch.h"

static uint32_t video_output[video_width * video_height] = {};
static uint32_t video_output_without_overlay[video_width * video_height] = {};
static bool language_rocker_switch = false;

auto video_get_output_buffer() -> uint32_t* { return video_output; }

auto video_set_rocker_switch(bool local) -> void {
  language_rocker_switch = local;
}

static inline auto get_r_value(uint32_t rgb) -> uint8_t {
  return static_cast<uint8_t>(rgb & 0xFF);
}
static inline auto get_g_value(uint32_t rgb) -> uint8_t {
  return static_cast<uint8_t>((rgb >> 8) & 0xFF);
}
static inline auto get_b_value(uint32_t rgb) -> uint8_t {
  return static_cast<uint8_t>((rgb >> 16) & 0xFF);
}
const int SRCOFFS_40COL = 0;
const int SRCOFFS_80COL = (SRCOFFS_40COL + 256);
const int SRCOFFS_LORES = (SRCOFFS_80COL + 128);
const int SRCOFFS_HIRES = (SRCOFFS_LORES + 16);
const int SRCOFFS_DHIRES = (SRCOFFS_HIRES + 512);
const int SRCOFFS_TOTAL = (SRCOFFS_DHIRES + 2560);

static inline auto soft_stretch_mono(VideoSurface* src, int src_x, int src_y,
                                     int src_w, int src_h, VideoSurface* dst,
                                     int dst_x, int dst_y, int dst_w, int dst_h,
                                     uint32_t brush) -> void {
  VideoRect srcrect = {src_x, src_y, src_w, src_h};
  VideoRect dstrect = {dst_x, dst_y, dst_w, dst_h};
  video_soft_stretch_mono8(src, &srcrect, dst, &dstrect, brush, 0);
}

// video scanner constants
int const h_clock_0_state = 0x18;  // H[543210] = 011000
int const h_clocks = 65;          // clocks per horizontal scan (including HBL)
int const h_pe_clock = 40;  // clock when HPE (horizontal preset enable) goes low
int const h_preset_clock = 41;    // clock when H state presets
int const ntsc_scan_lines = 262;  // total scan lines including VBL (NTSC)
int const pal_scan_lines = 312;   // total scan lines including VBL (PAL)
int const v_line_0_state = 0x100;  // V[543210CBA] = 100000000
int const v_preset_line = 256;     // line when V state presets

using UpdateFunc = bool (*)(int, int, int, int, int);

static uint8_t celldirty[text_columns][dirty_cell_rows] = {};
static uint32_t customcolors[NUM_COLOR_PALETTE] =
    {};  // MONOCHROME is last custom color

VideoSurface* device_bitmap;
static uint8_t* framebufferbits;
static VideoColor framebufferinfo[max_palette_size] = {};

auto video_get_output_palette() -> VideoColor* { return framebufferinfo; }

auto video_resolve_text_fg_rgb() -> uint32_t {
  const VideoColor* pal = framebufferinfo;
  size_t idx = 0;
  switch (videotype) {
    case VT_MONO_AMBER:
      idx = MONOCHROME_AMBER;
      break;
    case VT_MONO_GREEN:
      idx = MONOCHROME_GREEN;
      break;
    case VT_MONO_WHITE:
      idx = MONOCHROME_WHITE;
      break;
    case VT_MONO_CUSTOM:
      idx = MONOCHROME_CUSTOM;
      break;
    default:
      return 0x00FFFFFFU;
  }
  return (static_cast<uint32_t>(pal[idx].r) << 16U) |
         (static_cast<uint32_t>(pal[idx].g) << 8U) |
         static_cast<uint32_t>(pal[idx].b);
}

auto video_set_status_leds(uint8_t fdd1_led, uint8_t fdd2_led, uint8_t hdd_led,
                           int show_frames) -> void {
  if (status_surface == nullptr || status_surface->pixels == nullptr) {
    return;
  }
  if (font_sfc == nullptr && !fonts_initialization()) {
    return;
  }
  if (show_frames > 0) {
    status_cycle = show_frames;
  }
  constexpr int16_t rx = 4;
  constexpr int16_t ry = 22;
  constexpr int16_t rw = static_cast<int16_t>(STATUS_PANEL_W - 8);
  constexpr int16_t rh = static_cast<int16_t>(STATUS_PANEL_H - 25);
  if (rx >= 0 && ry >= 0 && (rx + rw) <= status_surface->w &&
      (ry + rh) <= status_surface->h) {
    for (int y = ry; y < ry + rh; ++y) {
      std::memset(status_surface->pixels +
                      static_cast<ptrdiff_t>(y * status_surface->pitch) + rx,
                  DARK_BLUE, static_cast<size_t>(rw));
    }
  }
  constexpr uint8_t led_char_base = 1;
  std::array<char, 2> glyph = {'\0', '\0'};
  glyph.at(0) = static_cast<char>(led_char_base + fdd1_led);
  font_print(8, 23, glyph.data(), status_surface, 4.0F, 2.7F);
  glyph.at(0) = static_cast<char>(led_char_base + fdd2_led);
  font_print(40, 23, glyph.data(), status_surface, 4.0F, 2.7F);
  glyph.at(0) = static_cast<char>(led_char_base + hdd_led);
  font_print(71, 23, glyph.data(), status_surface, 4.0F, 2.7F);
}

static uint8_t* frameoffsettable[video_height] = {};
static uint8_t* hires_bank1;
static uint8_t* hires_bank0;

VideoSurface* logo_bitmap = nullptr;
static VideoSurface* charset40 = nullptr;
static bool multi_language_charset = false;

VideoSurface* status_surface = nullptr;
int status_cycle = 0;

VideoSurface* origscreen = nullptr;
VideoSurface* source_bitmap = nullptr;

static uint8_t* source_pixels;
static VideoColor source_header[max_palette_size] = {};
const int MAX_SOURCE_Y = 512 * 2;
static uint8_t* source_start_of_line[MAX_SOURCE_Y] = {};
static uint8_t* text_bank1;
static uint8_t* text_bank0;

static inline auto set_source_pixel(int x, int y, uint8_t c) -> void {
  source_start_of_line[y][x] = c;
}

static inline auto set_frame_color(int i, uint8_t r1, uint8_t g1, uint8_t b1)
    -> void {
  framebufferinfo[i].r = r1;
  framebufferinfo[i].g = g1;
  framebufferinfo[i].b = b1;
}

static uint8_t hgrpixelmatrix[apple2_visible_width][apple2_visible_height +
                                                    (2 * hgr_matrix_yoffset)] =
    {};
static uint8_t colormixbuffer[6] = {};
static uint16_t colormixmap[6][6][6] = {};

static int alt_char_set_offset = 0;
static bool displaypage2 = false;
static bool displaypage2_latched = false;
static uint8_t* framebufferaddr = (uint8_t*)nullptr;
static int framebufferpitch = 0;
bool graphicsmode = false;
static volatile bool hasrefreshed = false;
static uint32_t lastpageflip = 0;
uint32_t monochrome =
    RGB(default_gray_component, default_gray_component, default_gray_component);
static bool redrawfull = true;
static constexpr int status_panel_margin = 5;
static bool status_panel_was_visible = false;
static std::unique_ptr<uint8_t[], void (*)(void*)> vidlastmem(nullptr, free);
uint32_t video_mode = VF_TEXT;
static uint32_t debug_video_mode = VF_TEXT;
static uint32_t vidmode_latched = VF_TEXT;
uint32_t videotype = VT_COLOR_STANDARD;
bool singlethreaded = true;
std::atomic<bool> frame_ready(false);
std::atomic<uint64_t> frame_generation(0);

static inline auto sw_80col() -> bool { return (video_mode & VF_80COL) != 0; }
static inline auto sw_dhires() -> bool {
  return (video_mode & VF_DHIRES) != 0;
}
static inline auto sw_hires() -> bool { return (video_mode & VF_HIRES) != 0; }
static inline auto sw_mask2() -> bool { return (video_mode & VF_MASK2) != 0; }
static inline auto sw_mixed() -> bool { return (video_mode & VF_MIXED) != 0; }
static inline auto sw_page2() -> bool { return (video_mode & VF_PAGE2) != 0; }
static inline auto sw_text() -> bool { return (video_mode & VF_TEXT) != 0; }

static inline auto swl_80col() -> bool {
  return (vidmode_latched & VF_80COL) != 0;
}
static inline auto swl_dhires() -> bool {
  return (vidmode_latched & VF_DHIRES) != 0;
}
static inline auto swl_hires() -> bool {
  return (vidmode_latched & VF_HIRES) != 0;
}
static inline auto swl_mixed() -> bool {
  return (vidmode_latched & VF_MIXED) != 0;
}
static inline auto swl_text() -> bool {
  return (vidmode_latched & VF_TEXT) != 0;
}

static bool text_flash_state = false;
static bool text_flash_flag = false;
static uint32_t text_flash_cnt = 0;

bool show_leds = true;

static auto draw_dhires_source() -> void;
static auto draw_hires_source() -> void;
static auto draw_hires_source_half_shift_dim() -> void;
static auto draw_lores_source() -> void;
static auto draw_mono_dhires_source() -> void;
static auto draw_mono_hires_source() -> void;
static auto draw_mono_lores_source() -> void;
static auto draw_mono_text_source(VideoSurface* dc) -> void;
static auto draw_text_source(VideoSurface* dc) -> void;
static auto load_charset() -> VideoSurface*;

static std::thread video_worker_thread_;
static std::atomic<bool> video_worker_active_{false};
static std::atomic<bool> video_worker_terminate_{false};
static std::atomic<bool> video_worker_refresh_{false};
static std::mutex video_worker_mutex;
std::recursive_mutex video_draw_mutex;
static std::condition_variable video_cv;

static char display_pipeline_[(0x2000 * 4) + (0x400 * 4)] = {};

static auto copy_source(int destx, int desty, int xsize, int ysize, int sourcex,
                        int sourcey) -> void {
  uint8_t* currdestptr = frameoffsettable[desty] + destx;
  uint8_t* currsourceptr = source_start_of_line[sourcey] + sourcex;
  while ((ysize--) != 0) {
    if (((ysize & 1) != 0) || VT_COLOR_TVEMU > videotype) {
      memcpy(currdestptr, currsourceptr, xsize);
    } else {
      memset(currdestptr, 0, xsize);
    }
    currdestptr += framebufferpitch;
    currsourceptr += SRCOFFS_TOTAL;
  }
}

static auto create_frame_offset_table(uint8_t* addr, int pitch) -> void {
  if (framebufferaddr == addr && framebufferpitch == pitch) {
    return;
  }
  framebufferaddr = addr;
  framebufferpitch = pitch;

  for (uint32_t loop = 0; loop < video_height; loop++) {
    frameoffsettable[loop] =
        framebufferaddr + static_cast<ptrdiff_t>(framebufferpitch * loop);
  }
}

static auto create_identity_palette() -> void {
  memset(framebufferinfo, 0, max_palette_size * sizeof(VideoColor));
  set_frame_color(DEEP_RED, 0xD0, 0x00, 0x30);
  set_frame_color(LIGHT_BLUE, 0x60, 0xA0, 0xFF);
  set_frame_color(BROWN, 0x80, 0x50, 0x00);
  set_frame_color(ORANGE, 0xFF, 0x80, 0x00);
  set_frame_color(PINK, 0xFF, 0x90, 0x80);
  set_frame_color(AQUA, 0x40, 0xFF, 0x90);

  set_frame_color(HGR_BLACK, 0x00, 0x00, 0x00);
  set_frame_color(HGR_WHITE, 0xFF, 0xFF, 0xFE);
  set_frame_color(HGR_BLUE, 0x00, 0x80, 0xFF);
  set_frame_color(HGR_RED, 0xF0, 0x50, 0x00);
  set_frame_color(HGR_GREEN, 0x20, 0xC0, 0x00);
  set_frame_color(HGR_MAGENTA, 0xA0, 0x00, 0xFF);
  set_frame_color(HGR_GREY1, 0x80, 0x80, 0x80);
  set_frame_color(HGR_GREY2, 0x80, 0x80, 0x80);
  set_frame_color(HGR_YELLOW, 0xD0, 0xB0, 0x10);
  set_frame_color(HGR_AQUA, 0x20, 0xB0, 0xB0);
  set_frame_color(HGR_PURPLE, 0x60, 0x50, 0xE0);
  set_frame_color(HGR_PINK, 0xD0, 0x40, 0xA0);

  set_frame_color(MONOCHROME_CUSTOM, get_r_value(monochrome),
                  get_g_value(monochrome), get_b_value(monochrome));

  set_frame_color(MONOCHROME_AMBER, 0xFF, 0x80, 0x00);
  set_frame_color(MONOCHROME_GREEN, 0x00, 0xC0, 0x00);
  set_frame_color(MONOCHROME_WHITE, 0xFF, 0xFF, 0xFF);
  set_frame_color(BLACK, 0x00, 0x00, 0x00);
  set_frame_color(DARK_RED, 0x80, 0x00, 0x00);
  set_frame_color(DARK_GREEN, 0x00, 0x80, 0x00);
  set_frame_color(DARK_YELLOW, 0x80, 0x80, 0x00);
  set_frame_color(DARK_BLUE, 0x00, 0x00, 0x80);
  set_frame_color(DARK_MAGENTA, 0x80, 0x00, 0x80);
  set_frame_color(DARK_CYAN, 0x00, 0x80, 0x80);
  set_frame_color(LIGHT_GRAY, 0xC0, 0xC0, 0xC0);
  set_frame_color(MONEY_GREEN, 0xC0, 0xDC, 0xC0);
  set_frame_color(SKY_BLUE, 0xA6, 0xCA, 0xF0);
  set_frame_color(CREAM, 0xFF, 0xFB, 0xF0);
  set_frame_color(MEDIUM_GRAY, 0xA0, 0xA0, 0xA4);
  set_frame_color(DARK_GRAY, 0x80, 0x80, 0x80);
  set_frame_color(RED, 0xFF, 0x00, 0x00);
  set_frame_color(GREEN, 0x00, 0xFF, 0x00);
  set_frame_color(YELLOW, 0xFF, 0xFF, 0x00);
  set_frame_color(BLUE, 0x00, 0x00, 0xFF);
  set_frame_color(MAGENTA, 0xFF, 0x00, 0xFF);
  set_frame_color(CYAN, 0x00, 0xFF, 0xFF);
  set_frame_color(WHITE, 0xFF, 0xFF, 0xFF);

  set_frame_color(LIGHT_SKY_BLUE, 80, 192, 255);
  set_frame_color(DARKER_SKY_BLUE, 0, 128, 192);
  set_frame_color(DEEP_SKY_BLUE, 0, 64, 128);
  set_frame_color(DARKER_CYAN, 0, 63, 63);
  set_frame_color(DARKEST_CYAN, 0, 31, 31);
  set_frame_color(HALF_ORANGE, 128, 64, 0);
  set_frame_color(DARKER_BLUE, 0x00, 0x00, 63);
  set_frame_color(DARKER_YELLOW, 0x00, 63, 63);
  set_frame_color(DARKEST_YELLOW, 0x00, 31, 31);
  set_frame_color(LIGHTEST_GRAY, 223, 223, 223);
  set_frame_color(DARKER_GREEN, 0x00, 63, 0x00);
  set_frame_color(DARKEST_GREEN, 0x00, 31, 0x00);
}

static auto video_init_buffers() -> void {
  const std::lock_guard<std::recursive_mutex> lock(video_draw_mutex);

  memcpy(source_header, framebufferinfo,
         max_palette_size * sizeof(VideoColor));

  if (device_bitmap) {
    video_destroy_surface(device_bitmap);
  }
  device_bitmap = video_create_surface(video_width, video_height, 1);

  if (origscreen) {
    video_destroy_surface(origscreen);
  }
  origscreen =
      video_create_surface(static_cast<int>(system_state.screen_width),
                           static_cast<int>(system_state.screen_height), 1);

  if (device_bitmap == nullptr || origscreen == nullptr) {
    fprintf(stderr, "device_bitmap or origscreen was not created\n");
    return;
  }

  framebufferbits = device_bitmap->pixels;
  memcpy(device_bitmap->palette.data(), source_header,
         max_palette_size * sizeof(VideoColor));
  memcpy(origscreen->palette.data(), source_header,
         max_palette_size * sizeof(VideoColor));

  if (status_surface) {
    video_destroy_surface(status_surface);
  }
  status_surface = video_create_surface(STATUS_PANEL_W, STATUS_PANEL_H, 1);
  if (status_surface == nullptr) {
    fprintf(stderr, "status_surface was not created\n");
    return;
  }
  memcpy(status_surface->palette.data(), source_header,
         max_palette_size * sizeof(VideoColor));

  VideoRect srect{};
  uint8_t mybluez = DARK_BLUE;
  uint8_t myyell = YELLOW;

  srect.x = srect.y = 0;
  srect.w = STATUS_PANEL_W;
  srect.h = STATUS_PANEL_H;
  memset(status_surface->pixels, mybluez,
         static_cast<size_t>(STATUS_PANEL_W * STATUS_PANEL_H));
  rectangle(status_surface, 0, 0, STATUS_PANEL_W - 1, STATUS_PANEL_H - 1,
            myyell);
  rectangle(status_surface, 2, 2, STATUS_PANEL_W - 5, STATUS_PANEL_H - 5,
            myyell);
  if (font_sfc == nullptr) {
    fonts_initialization();
  }
  if (font_sfc != nullptr) {
    const float scale_x = 1.3F;
    const float scale_y = 1.5F;
    const int text_y = 6;
    font_print(7, text_y, "FDD1", status_surface, scale_x, scale_y);
    font_print(40, text_y, "FDD2", status_surface, scale_x, scale_y);
    font_print(74, text_y, "HDD", status_surface, scale_x, scale_y);
  }
  if (source_bitmap) {
    video_destroy_surface(source_bitmap);
  }
  source_bitmap = video_create_surface(SRCOFFS_TOTAL, MAX_SOURCE_Y, 1);
  if (source_bitmap == nullptr) {
    fprintf(stderr, "source_bitmap was not created\n");
    return;
  }

  source_pixels = source_bitmap->pixels;
  memcpy(source_bitmap->palette.data(), framebufferinfo,
         256 * sizeof(VideoColor));

  for (int y = 0; y < MAX_SOURCE_Y; y++) {
    source_start_of_line[y] =
        source_pixels + static_cast<ptrdiff_t>(SRCOFFS_TOTAL * y);
  }

  memset(source_pixels, 0, static_cast<size_t>(SRCOFFS_TOTAL * MAX_SOURCE_Y));

  if (charset40 == nullptr) {
    charset40 = load_charset();
  }

  if ((videotype != VT_MONO_CUSTOM) && (videotype != VT_MONO_AMBER) &&
      (videotype != VT_MONO_GREEN) && (videotype != VT_MONO_WHITE)) {
    draw_text_source(source_bitmap);

    draw_lores_source();
    if (videotype == VT_COLOR_HALF_SHIFT_DIM) {
      draw_hires_source_half_shift_dim();
    } else {
      draw_hires_source();
    }
    draw_dhires_source();
  } else {
    draw_mono_text_source(source_bitmap);

    draw_mono_lores_source();
    draw_mono_hires_source();
    draw_mono_dhires_source();
  }
}

auto draw_dhires_source() -> void {
  uint8_t colorval[16] = {
      BLACK,  DARK_BLUE, DARK_GREEN, BLUE,    BROWN,     LIGHT_GRAY,
      GREEN,  AQUA,      DEEP_RED,   MAGENTA, DARK_GRAY, LIGHT_BLUE,
      ORANGE, PINK,      YELLOW,     WHITE,
  };

  constexpr int OFFSET = 3;
  constexpr int SIZE = 10;
  for (int column = 0; column < 256; column++) {
    int coloffs = SIZE * column;
    for (unsigned byteval = 0; byteval < 256; byteval++) {
      int color[SIZE] = {};
      memset(color, 0, sizeof(color));
      unsigned pattern = (static_cast<uint16_t>(
          (static_cast<uint8_t>(byteval)) |
          (static_cast<uint16_t>(static_cast<uint8_t>(column))) << 8));
      int pixel = 0;
      for (pixel = 1; pixel < 15; pixel++) {
        if ((pattern & (1U << pixel)) != 0U) {
          int pixelcolor = 1 << ((pixel - OFFSET) & 3);
          if ((pixel >= OFFSET + 2) && (pixel < SIZE + OFFSET + 2) &&
              ((pattern & (0x7U << (pixel - 4))) != 0U)) {
            color[pixel - (OFFSET + 2)] |= pixelcolor;
          }
          if ((pixel >= OFFSET + 1) && (pixel < SIZE + OFFSET + 1) &&
              ((pattern & (0xFU << (pixel - 4))) != 0U)) {
            color[pixel - (OFFSET + 1)] |= pixelcolor;
          }
          if ((pixel >= OFFSET + 0) && (pixel < SIZE + OFFSET + 0)) {
            color[pixel - (OFFSET + 0)] |= pixelcolor;
          }
          if ((pixel >= OFFSET - 1) && (pixel < SIZE + OFFSET - 1) &&
              ((pattern & (0xFU << (pixel + 1))) != 0U)) {
            color[pixel - (OFFSET - 1)] |= pixelcolor;
          }
          if ((pixel >= OFFSET - 2) && (pixel < SIZE + OFFSET - 2) &&
              ((pattern & (0x7U << (pixel + 2))) != 0U)) {
            color[pixel - (OFFSET - 2)] |= pixelcolor;
          }
        }
      }

      if (videotype == VT_COLOR_TEXT_OPTIMIZED) {
        // Activate for fringe reduction on white hgr text
        // drawback: loss of color mix patterns in hgr mode.
        // select videotype by index

        for (pixel = 0; pixel < 13; pixel++) {
          if ((pattern & (0xF << pixel)) ==
              static_cast<unsigned>(0xF << pixel)) {
            for (int pos = pixel; pos < pixel + 4; pos++) {
              if (pos >= OFFSET && pos < SIZE + OFFSET) {
                color[pos - OFFSET] = 15;
              }
            }
          }
        }
      }

      int y = byteval << 1;
      for (int x = 0; x < SIZE; x++) {
        set_source_pixel(SRCOFFS_DHIRES + coloffs + x, y, colorval[color[x]]);
        set_source_pixel(SRCOFFS_DHIRES + coloffs + x, y + 1,
                         colorval[color[x]]);
      }
    }
  }
}

namespace {

enum ColorMapping : uint8_t {
  CM_Magenta,
  CM_Blue,
  CM_Green,
  CM_Orange,
  CM_Black,
  CM_White,
  NUM_COLOR_MAPPING,
};

const uint8_t color_index[NUM_COLOR_MAPPING] = {
    HGR_MAGENTA, HGR_BLUE, HGR_GREEN, HGR_RED, HGR_BLACK, HGR_WHITE,
};

}  // namespace

auto draw_hires_source_half_shift_dim() -> void {
  for (int column = 0; column < 16; column++) {
    int coloffs = column << 5;

    for (unsigned byte = 0; byte < 256; byte++) {
      bool pixels[11] = {};

      pixels[0] = (column & 4) != 0;
      pixels[1] = (column & 8) != 0;
      pixels[9] = (column & 1) != 0;
      pixels[10] = (column & 2) != 0;

      int bit_mask = 1;
      int pixel = 0;
      for (pixel = 2; pixel < 9; pixel++) {
        pixels[pixel] = ((byte & bit_mask) != 0);
        bit_mask <<= 1;
      }

      int hibit = ((byte & 0x80) != 0) ? 1 : 0;
      int x = 0;
      int y = byte << 1;

      while (x < 28) {
        int adj = (x >= 14) ? 2 : 0;
        int odd = (x >= 14) ? 1 : 0;

        for (pixel = 2; pixel < 9; pixel++) {
          int color = CM_Black;
          if (pixels[pixel]) {
            if (pixels[pixel - 1] || pixels[pixel + 1]) {
              color = CM_White;
            } else {
              color = ((odd ^ (pixel & 1)) << 1) | hibit;
            }
          } else if ((pixels[pixel - 1] && pixels[pixel + 1]) &&
                     (!(pixels[pixel - 2] && pixels[pixel + 2])))
          // Activate for fringe reduction on white hgr text -
          // drawback: loss of color mix patterns in hgr mode.
          // select videotype by index exclusion
          {
            color = ((odd ^ ((pixel & 1) == 0 ? 1 : 0)) << 1) | hibit;
          }

          /*
             Address Binary   -> Displayed
2000:01 0---0001 -> 1 0 0 0  column 1
2400:81 1---0001 ->  1 0 0 0 half-pixel shift right
2800:02 1---0010 -> 0 1 0 0  column 2

2000:02 column 2
2400:82 half-pixel shift right
2800:04 column 3

2000:03 0---0011 -> 1 1 0 0  column 1 & 2
2400:83 1---0011 ->  1 1 0 0 half-pixel shift right
2800:06 1---0110 -> 0 1 1 0  column 2 & 3
*/
          switch (color) {
            case CM_Magenta:
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y,
                               HGR_MAGENTA);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               DARK_MAGENTA);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                               HGR_MAGENTA);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               DARK_MAGENTA);
              break;
            case CM_Blue:
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               HGR_BLUE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 2, y,
                               DARK_BLUE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               HGR_BLUE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 2, y + 1,
                               DARK_BLUE);
              if ((hibit != 0) && (pixel <= 2)) {
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y,
                                 DARK_BLUE);
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                                 DARK_BLUE);
              }

              break;
            case CM_Green:
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y, HGR_GREEN);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               DARK_GREEN);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                               HGR_GREEN);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               DARK_GREEN);
              break;
            case CM_Orange:
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               HGR_RED);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 2, y, BROWN);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               HGR_RED);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 2, y + 1,
                               BROWN);
              if ((hibit != 0) && (pixel <= 2)) {
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y, BROWN);
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                                 BROWN);
              }

              break;
            case CM_Black:
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y, HGR_BLACK);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               HGR_BLACK);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                               HGR_BLACK);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               HGR_BLACK);
              break;
            case CM_White:
              // Maintain solid white pixel rendering without half-shift
              // dithering
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y, HGR_WHITE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                               HGR_WHITE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                               HGR_WHITE);
              set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                               HGR_WHITE);
              if ((hibit != 0) && (pixel <= 2)) {
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y,
                                 HGR_WHITE);
                set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                                 HGR_WHITE);
              }

              break;
            default:
              break;
          }
          x += 2;
        }
      }
    }
  }
}

auto draw_hires_source() -> void {
  for (int column = 0; column < 16; column++) {
    int coloffs = column << 5;

    for (unsigned byte = 0; byte < 256; byte++) {
      bool pixels[11] = {};

      pixels[0] = (column & 4) != 0;
      pixels[1] = (column & 8) != 0;
      pixels[9] = (column & 1) != 0;
      pixels[10] = (column & 2) != 0;

      int bit_mask = 1;
      int pixel = 0;
      for (pixel = 2; pixel < 9; pixel++) {
        pixels[pixel] = ((byte & bit_mask) != 0);
        bit_mask <<= 1;
      }

      int hibit = ((byte & 0x80) != 0) ? 1 : 0;
      int x = 0;
      int y = byte << 1;

      while (x < 28) {
        int adj = (x >= 14) ? 2 : 0;
        int odd = (x >= 14) ? 1 : 0;

        for (pixel = 2; pixel < 9; pixel++) {
          int color = CM_Black;
          if (pixels[pixel]) {
            if (pixels[pixel - 1] || pixels[pixel + 1]) {
              color = CM_White;
            } else {
              color = ((odd ^ (pixel & 1)) << 1) | hibit;
            }
          } else if ((pixels[pixel - 1] && pixels[pixel + 1]) &&
                     ((videotype == VT_COLOR_STANDARD) ||
                      (videotype == VT_COLOR_TVEMU) ||
                      !(pixels[pixel - 2] && pixels[pixel + 2]))) {
            color = ((odd ^ ((pixel & 1) == 0 ? 1 : 0)) << 1) | hibit;
          }

          set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y,
                           color_index[color]);
          set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y,
                           color_index[color]);

          if (VT_COLOR_TVEMU > videotype) {
            set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                             color_index[color]);
            set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                             color_index[color]);
          } else {
            set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj, y + 1,
                             color_index[0]);
            set_source_pixel(SRCOFFS_HIRES + coloffs + x + adj + 1, y + 1,
                             color_index[0]);
          }

          x += 2;
        }
      }
    }
  }
}

auto draw_lores_source() -> void {
  uint8_t colorval[16] = {
      BLACK, DEEP_RED,   DARK_BLUE, MAGENTA, DARK_GREEN, DARK_GRAY,
      BLUE,  LIGHT_BLUE, BROWN,     ORANGE,  LIGHT_GRAY, PINK,
      GREEN, YELLOW,     AQUA,      WHITE,
  };
  for (int color = 0; color < 16; color++) {
    for (int x = 0; x < 16; x++) {
      for (int y = 0; y < 16; y++) {
        set_source_pixel(SRCOFFS_LORES + x, (color << 4) + y, colorval[color]);
      }
    }
  }
}

static auto get_monochrome_index() -> int {
  int mono_index = 0;

  switch (videotype) {
    case VT_MONO_AMBER:
      mono_index = MONOCHROME_AMBER;
      break;
    case VT_MONO_GREEN:
      mono_index = MONOCHROME_GREEN;
      break;
    case VT_MONO_WHITE:
      mono_index = MONOCHROME_WHITE;
      break;
    default:
      mono_index = MONOCHROME_CUSTOM;
      break;
  }

  return mono_index;
}

auto draw_mono_dhires_source() -> void {
  int mono_color = get_monochrome_index();

  for (int column = 0; column < 256; column++) {
    int coloffs = 10 * column;
    for (unsigned byteval = 0; byteval < 256; byteval++) {
      unsigned pattern = (static_cast<uint16_t>(
          (static_cast<uint8_t>(byteval)) |
          (static_cast<uint16_t>(static_cast<uint8_t>(column))) << 8));
      int y = byteval << 1;
      for (int x = 0; x < 10; x++) {
        uint8_t colorval =
            ((pattern & (1U << (x + 3))) != 0U) ? mono_color : BLACK;

        set_source_pixel(SRCOFFS_DHIRES + coloffs + x, y, colorval);
        set_source_pixel(SRCOFFS_DHIRES + coloffs + x, y + 1, colorval);
      }
    }
  }
}

auto draw_mono_hires_source() -> void {
  int mono_color = get_monochrome_index();

  for (int column = 0; column < 512; column += 16) {
    for (int y = 0; y < 512; y += 2) {
      unsigned val = (y >> 1);
      for (int x = 0; x < 16; x += 2) {
        uint8_t colorval = ((val & 1U) != 0U) ? mono_color : BLACK;
        val >>= 1;
        set_source_pixel(SRCOFFS_HIRES + column + x, y, colorval);
        set_source_pixel(SRCOFFS_HIRES + column + x + 1, y, colorval);
        set_source_pixel(SRCOFFS_HIRES + column + x, y + 1, colorval);
        set_source_pixel(SRCOFFS_HIRES + column + x + 1, y + 1, colorval);
      }
    }
  }
}

auto draw_mono_lores_source() -> void {
  int mono_color = get_monochrome_index();
  for (int color = 0; color < 16; color++) {
    for (int x = 0; x < 16; x++) {
      for (int y = 0; y < 16; y++) {
        uint8_t colorval =
            (((color >> (x & 3)) & 1) != 0) ? mono_color : BLACK;
        set_source_pixel(SRCOFFS_LORES + x, (color << 4) + y, colorval);
      }
    }
  }
}

auto draw_mono_text_source(VideoSurface* dst_dc) -> void {
  if (charset40 == nullptr) {
    return;
  }
  uint8_t brush = 0;
  switch (videotype) {
    case VT_MONO_AMBER:
      brush = MONOCHROME_AMBER;
      break;
    case VT_MONO_GREEN:
      brush = MONOCHROME_GREEN;
      break;
    case VT_MONO_WHITE:
      brush = MONOCHROME_WHITE;
      break;
    default:
      brush = MONOCHROME_CUSTOM;
      break;
  }

  if ((current_apple2_type == A2TYPE_APPLE2) ||
      (current_apple2_type == A2TYPE_APPLE2PLUS) ||
      (current_apple2_type == A2TYPE_APPLE2JPLUS)) {
    soft_stretch_mono(charset40, 0, 0, 128, 128, dst_dc, SRCOFFS_40COL, 0, 256,
                      256, brush);
  } else {
    int max_language = multi_language_charset ? 2 : 1;
    for (int language = 0; language < max_language; language++) {
      /* When ROM contains two character sets: US/default set is the second
       * (starting at offset 128), while the local language set is always the
       * first (offset 0). */
      int src_y_ofs = ((language == 0) && multi_language_charset) ? 128 : 0;
      int dst_y_ofs = language * (MAX_SOURCE_Y / 2);

      soft_stretch_mono(charset40, 0, src_y_ofs, 128, 128, dst_dc, SRCOFFS_40COL,
                        dst_y_ofs, 256, 256, brush);
      soft_stretch_mono(dst_dc, 0, dst_y_ofs, 256, 256, dst_dc, SRCOFFS_40COL,
                        256 + dst_y_ofs, 256, 256, brush);
      soft_stretch_mono(dst_dc, 0, dst_y_ofs, 256, 64, dst_dc, SRCOFFS_40COL,
                        64 + dst_y_ofs, 256, 64, brush);

      if (current_apple2_type == A2TYPE_APPLE2E) {
        soft_stretch_mono(dst_dc, 0, 256 + dst_y_ofs, 256, 32, dst_dc,
                          SRCOFFS_40COL, 256 + 64 + dst_y_ofs, 256, 32, brush);
      }
    }

    soft_stretch_mono(dst_dc, 0, 0, 256, MAX_SOURCE_Y, dst_dc, SRCOFFS_80COL, 0,
                      128, MAX_SOURCE_Y, brush);
  }
}

auto draw_text_source(VideoSurface* dc) -> void {
  if (charset40 == nullptr) {
    return;
  }
  uint8_t brush = get_monochrome_index();

  if ((current_apple2_type == A2TYPE_APPLE2) ||
      (current_apple2_type == A2TYPE_APPLE2PLUS) ||
      (current_apple2_type == A2TYPE_APPLE2JPLUS)) {
    soft_stretch_mono(charset40, 0, 0, 128, 128, dc, SRCOFFS_40COL, 0, 256, 256,
                      brush);
  } else {
    int max_language = multi_language_charset ? 2 : 1;
    for (int language = 0; language < max_language; language++) {
      /* When ROM contains two character sets: US/default set is the second
       * (starting at offset 128), while the local language set is always the
       * first (offset 0). */
      int src_y_ofs = ((language == 0) && multi_language_charset) ? 128 : 0;
      int dst_y_ofs = language * (MAX_SOURCE_Y / 2);

      soft_stretch_mono(charset40, 0, src_y_ofs, 128, 128, dc, SRCOFFS_40COL,
                        dst_y_ofs, 256, 256, brush);
      soft_stretch_mono(dc, 0, dst_y_ofs, 256, 256, dc, SRCOFFS_40COL,
                        256 + dst_y_ofs, 256, 256, brush);
      soft_stretch_mono(dc, 0, dst_y_ofs, 256, 64, dc, SRCOFFS_40COL,
                        64 + dst_y_ofs, 256, 64, brush);

      if (current_apple2_type == A2TYPE_APPLE2E) {
        soft_stretch_mono(dc, 0, 256 + dst_y_ofs, 256, 32, dc, SRCOFFS_40COL,
                          256 + 64 + dst_y_ofs, 256, 32, brush);
      }
    }

    soft_stretch_mono(dc, 0, 0, 256, MAX_SOURCE_Y, dc, SRCOFFS_80COL, 0, 128,
                      MAX_SOURCE_Y, brush);
  }
}

static auto set_last_drawn_image() -> void {
  if (vidlastmem == nullptr) {
    return;
  }
  memcpy(vidlastmem.get() + 0x400, text_bank0, 0x400);
  if (swl_hires()) {
    memcpy(vidlastmem.get() + 0x2000, hires_bank0, 0x2000);
  }
  if (swl_dhires() && swl_hires()) {
    memcpy(vidlastmem.get(), hires_bank1, 0x2000);
  } else if (swl_80col()) {  // Don't test for !swl_hires(), as some 80-col text
                             // routines have swl_hires() set
    memcpy(vidlastmem.get(), text_bank1, 0x400);
  }
  int loop = 0;
  for (loop = 0; loop < 256; loop++) {
    *(memdirty + loop) &= ~2;
  }
}

// These "Update" functions update the SDL graphics buffer to be
// displayed on the host with what the "Draw" functions have
// drawn into the guest Apple graphics buffers.

static auto update_40col_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)x;
  (void)y;
  uint8_t ch = *(text_bank0 + offset);
  bool char_changed = (ch != *(vidlastmem.get() + offset + 0x400) ||
                       redrawfull || video_worker_active_);

  // FLASHing chars:
  // - FLASHing if:Alt Char Set is OFF && 0x40<=char<=0x7F
  // - The inverse of this char is located at: char+0x40
  bool char_flashing =
      (alt_char_set_offset == 0) && (ch >= 0x40) && (ch <= 0x7F);

  if (char_changed || (char_flashing && text_flash_flag)) {
    bool invert = char_flashing ? text_flash_state : false;

    copy_source(
        xpixel, ypixel, APPLE_FONT_WIDTH, APPLE_FONT_HEIGHT,
        SRCOFFS_40COL + ((ch & 0x0F) << 4),
        (ch & 0xF0) + alt_char_set_offset + (invert ? 0x40 : 0x00) +
            ((language_rocker_switch && multi_language_charset) ? 512 : 0));
    return true;
  }
  return false;
}

static inline auto update_80column_cell(uint8_t c, const int pixel_x,
                                        const int pixel_y, bool char_flashing)
    -> bool {
  bool invert = char_flashing ? text_flash_state : false;
  copy_source(
      pixel_x, pixel_y, (APPLE_FONT_WIDTH / 2), APPLE_FONT_HEIGHT,
      SRCOFFS_80COL + ((c & 15) << 3),
      ((c >> 4) << 4) + alt_char_set_offset + (invert ? 0x40 : 0x00) +
          ((language_rocker_switch && multi_language_charset) ? 512 : 0));
  return true;
}

static auto update_80col_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)x;
  (void)y;
  bool dirty = false;

  uint8_t c1 = *(text_bank1 + offset);
  uint8_t c0 = *(text_bank0 + offset);

  bool c1_changed = (c1 != *(vidlastmem.get() + offset + 0) || redrawfull ||
                     video_worker_active_);
  bool c0_changed = (c0 != *(vidlastmem.get() + offset + 0x400) || redrawfull ||
                     video_worker_active_);

  bool c1_flashing =
      (alt_char_set_offset == 0) && (c1 >= 0x40) && (c1 <= 0x7F);
  bool c0_flashing =
      (alt_char_set_offset == 0) && (c0 >= 0x40) && (c0 <= 0x7F);

  if (c1_changed || (c1_flashing && text_flash_flag)) {
    dirty = update_80column_cell(c1, xpixel, ypixel, c1_flashing);
  }

  if (c0_changed || (c0_flashing && text_flash_flag)) {
    dirty |= update_80column_cell(c0, xpixel + 7, ypixel, c0_flashing);
  }

  return dirty;
}

static auto update_dhires_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)y;
  bool dirty = false;
  int yoffset = 0;
  while (yoffset < 0x2000) {
    uint8_t byteval1 = (x > 0) ? *(hires_bank0 + offset + yoffset - 1) : 0;
    uint8_t byteval2 = *(hires_bank1 + offset + yoffset);
    uint8_t byteval3 = *(hires_bank0 + offset + yoffset);
    uint8_t byteval4 = (x < 39) ? *(hires_bank1 + offset + yoffset + 1) : 0;
    if ((byteval2 != *(vidlastmem.get() + offset + yoffset)) ||
        (byteval3 != *(vidlastmem.get() + offset + yoffset + 0x2000)) ||
        ((x > 0) &&
         ((byteval1 & 0x70) !=
          (*(vidlastmem.get() + offset + yoffset + 0x1FFF) & 0x70))) ||
        ((x < 39) && ((byteval4 & 0x07) !=
                      (*(vidlastmem.get() + offset + yoffset + 1) & 0x07))) ||
        redrawfull || video_worker_active_) {
      uint32_t dwordval = (byteval1 & 0x70) | ((byteval2 & 0x7F) << 7) |
                          ((byteval3 & 0x7F) << 14) | ((byteval4 & 0x07) << 21);
      auto render_dhires_segment = [&](int pixel_offset) -> void {
        int color = (xpixel + pixel_offset) & 3;
        uint32_t value = dwordval >> (4 + pixel_offset - color);
        copy_source(
            xpixel + pixel_offset, ypixel + (yoffset >> 9), 7, 2,
            SRCOFFS_DHIRES +
                (10 * (static_cast<uint8_t>(
                          (static_cast<uint16_t>(value) >> 8) & 0xFF))) +
                color,
            (static_cast<uint8_t>(value)) << 1);
      };
      render_dhires_segment(0);
      render_dhires_segment(7);
      dirty = true;
    }
    yoffset += 0x400;
  }

  return dirty;
}

static auto mix_colors(uint8_t c1, uint8_t c2) -> uint8_t {
  auto combination = [](uint8_t val1, uint8_t val2, uint8_t ref1,
                        uint8_t ref2) -> bool {
    return (val1 == ref1 && val2 == ref2) || (val1 == ref2 && val2 == ref1);
  };

  if (c1 == c2) {
    return c1;
  }
  if (combination(c1, c2, HGR_BLUE, HGR_RED)) {
    return HGR_GREY1;
  }
  if (combination(c1, c2, HGR_GREEN, HGR_MAGENTA)) {
    return HGR_GREY2;
  }
  if (combination(c1, c2, HGR_RED, HGR_GREEN)) {
    return HGR_YELLOW;
  }
  if (combination(c1, c2, HGR_BLUE, HGR_GREEN)) {
    return HGR_AQUA;
  }
  if (combination(c1, c2, HGR_BLUE, HGR_MAGENTA)) {
    return HGR_PURPLE;
  }
  if (combination(c1, c2, HGR_RED, HGR_MAGENTA)) {
    return HGR_PINK;
  }
  return MONOCHROME_CUSTOM;  // visible failure indicator
}

auto video_create_color_mix_map() -> void {
  int t = 0;
  int m = 0;
  int b = 0;
  uint8_t color_top = 0;
  uint8_t color_mid = 0;
  uint8_t color_bot = 0;
  uint16_t mix_top = 0;
  uint16_t mix_bot = 0;

  for (t = 0; t < 6; t++) {
    for (m = 0; m < 6; m++) {
      for (b = 0; b < 6; b++) {
        color_top = t | 0x10;
        color_mid = m | 0x10;
        color_bot = b | 0x10;
        if (color_mid < HGR_BLUE) {
          mix_top = mix_bot = color_mid;
        } else {
          if (color_top < HGR_BLUE) {
            mix_top = 0x00;
          } else {
            mix_top = mix_colors(color_mid, color_top);
          }
          if (color_bot < HGR_BLUE) {
            mix_bot = 0x00;
          } else {
            mix_bot = mix_colors(color_mid, color_bot);
          }
          if (mix_top == 0x00 && mix_bot != 0x00) {
            mix_top = mix_bot;
          } else if (mix_bot == 0x00 && mix_top != 0x00) {
            mix_bot = mix_top;
          } else if (mix_bot == 0x00 && mix_top == 0x00) {
            mix_bot = mix_top = color_mid;
          }
        }
        colormixmap[t][m][b] = (mix_top << 8) | mix_bot;
      }
    }
  }
}

static inline auto clamp_mix(int idx) noexcept -> int {
  return (idx >= 0 && idx < 6) ? idx : 0;
}

static auto mix_colors_vertical(int matx, int maty) -> void {
  uint16_t twoHalfPixel = 0;
  int bot1idx = 0;
  int bot2idx = 0;

  if (sw_mixed() && maty > 159) {
    if (maty < 161) {
      bot1idx = hgrpixelmatrix[matx][maty + 1] & 0x0F;
      bot2idx = 0;
    } else {
      bot1idx = bot2idx = 0;
    }
  } else {
    bot1idx = hgrpixelmatrix[matx][maty + 1] & 0x0F;
    bot2idx = hgrpixelmatrix[matx][maty + 2] & 0x0F;
  }

  twoHalfPixel = colormixmap[clamp_mix(hgrpixelmatrix[matx][maty - 2] & 0x0F)]
                            [clamp_mix(hgrpixelmatrix[matx][maty - 1] & 0x0F)]
                            [clamp_mix(hgrpixelmatrix[matx][maty] & 0x0F)];
  colormixbuffer[0] = (twoHalfPixel & 0xFF00) >> 8;
  colormixbuffer[1] = twoHalfPixel & 0x00FF;

  twoHalfPixel =
      colormixmap[clamp_mix(hgrpixelmatrix[matx][maty - 1] & 0x0F)][clamp_mix(
          hgrpixelmatrix[matx][maty] & 0x0F)][clamp_mix(bot1idx)];
  colormixbuffer[2] = (twoHalfPixel & 0xFF00) >> 8;
  colormixbuffer[3] = twoHalfPixel & 0x00FF;

  twoHalfPixel = colormixmap[clamp_mix(hgrpixelmatrix[matx][maty] & 0x0F)]
                            [clamp_mix(bot1idx)][clamp_mix(bot2idx)];
  colormixbuffer[4] = (twoHalfPixel & 0xFF00) >> 8;
  colormixbuffer[5] = twoHalfPixel & 0x00FF;
}

static auto copy_mixed_source(int x, int y, int sourcex, int sourcey) -> void {
  uint8_t* currsourceptr = source_start_of_line[sourcey] + sourcex;
  uint8_t* currdestptr = frameoffsettable[y << 1] + (x << 1);
  uint8_t* currptr = nullptr;

  int matx = x;
  int maty = hgr_matrix_yoffset + y;
  int count = 0;
  int bufxoffset = 0;
  int hgrlinesabove = (y > 0) ? 1 : 0;
  const int max_hgr_y = sw_mixed() ? 159 : 191;
  int hgrlinesbelow = (y < max_hgr_y) ? 1 : 0;
  int i = 0;
  int istart = 2 - (hgrlinesabove << 1);
  int iend = 3 + (hgrlinesbelow << 1);

  for (count = 0, bufxoffset = 0; count < 7; count++, bufxoffset += 2) {
    hgrpixelmatrix[matx + count][maty] = *(currsourceptr + bufxoffset);
    mix_colors_vertical(matx + count, maty);
    currptr = currdestptr + bufxoffset;
    if (hgrlinesabove != 0) {
      currptr -= framebufferpitch << 1;
    }
    for (i = istart; i <= iend; currptr += framebufferpitch, i++) {
      if ((~i & 1) != 0) {
        *currptr = *(currptr + 1) = colormixbuffer[i];
      } else {
        *currptr = 0;
      }
    }
  }
}

static auto update_hires_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)y;
  bool dirty = false;
  int yoffset = 0;
  while (yoffset < 0x2000) {
    uint8_t byteval1 = (x > 0) ? *(hires_bank0 + offset + yoffset - 1) : 0;
    uint8_t byteval2 = *(hires_bank0 + offset + yoffset);
    uint8_t byteval3 = (x < 39) ? *(hires_bank0 + offset + yoffset + 1) : 0;
    if ((byteval2 != *(vidlastmem.get() + offset + yoffset + 0x2000)) ||
        ((x > 0) &&
         ((byteval1 & 0x60) !=
          (*(vidlastmem.get() + offset + yoffset + 0x1FFF) & 0x60))) ||
        ((x < 39) &&
         ((byteval3 & 0x03) !=
          (*(vidlastmem.get() + offset + yoffset + 0x2001) & 0x03))) ||
        redrawfull || video_worker_active_) {
      int coloffs = ((byteval1 & 0x60) << 2) | ((byteval3 & 0x03) << 5);
      if (videotype == VT_COLOR_TVEMU) {
        copy_mixed_source(xpixel >> 1, (ypixel + (yoffset >> 9)) >> 1,
                          SRCOFFS_HIRES + coloffs + ((x & 1) << 4),
                          ((static_cast<int>(byteval2)) << 1));
      } else {
        copy_source(xpixel, ypixel + (yoffset >> 9), 14, 2,
                    SRCOFFS_HIRES + coloffs + ((x & 1) << 4),
                    ((static_cast<int>(byteval2)) << 1));
      }
      dirty = true;
    }
    yoffset += 0x400;
  }

  return dirty;
}

static auto update_lores_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)y;
  uint8_t val = *(text_bank0 + offset);
  if ((val != *(vidlastmem.get() + offset + 0x400)) || redrawfull ||
      video_worker_active_) {
    copy_source(xpixel, ypixel, 14, 8, SRCOFFS_LORES + ((x & 1) << 1),
                ((val & 0xF) << 4));
    copy_source(xpixel, ypixel + 8, 14, 8, SRCOFFS_LORES + ((x & 1) << 1),
                (val & 0xF0));
    return true;
  }
  return false;
}

static auto update_dlores_cell(int x, int y, int xpixel, int ypixel, int offset)
    -> bool {
  if (!vidlastmem) {
    return false;
  }
  (void)y;
  uint8_t auxval = *(text_bank1 + offset);
  uint8_t mainval = *(text_bank0 + offset);

  if ((auxval != *(vidlastmem.get() + offset)) ||
      (mainval != *(vidlastmem.get() + offset + 0x400)) || redrawfull ||
      video_worker_active_) {
    copy_source(xpixel, ypixel, 7, 8, SRCOFFS_LORES + ((x & 1) << 1),
                ((auxval & 0xF) << 4));
    copy_source(xpixel, ypixel + 8, 7, 8, SRCOFFS_LORES + ((x & 1) << 1),
                (auxval & 0xF0));
    copy_source(xpixel + 7, ypixel, 7, 8, SRCOFFS_LORES + ((x & 1) << 1),
                ((mainval & 0xF) << 4));
    copy_source(xpixel + 7, ypixel + 8, 7, 8, SRCOFFS_LORES + ((x & 1) << 1),
                (mainval & 0xF0));
    return true;
  }
  return false;
}

auto load_charset() -> VideoSurface* {
  VideoSurface* result = nullptr;

  if ((current_apple2_type == A2TYPE_APPLE2) ||
      (current_apple2_type == A2TYPE_APPLE2PLUS) ||
      (current_apple2_type == A2TYPE_APPLE2JPLUS)) {
    // character bitmap for II and IIplus
    result = video_load_xpm(charset40_IIplus_xpm);
  } else {
    switch (current_language) {
      case A2LANG_UK:
        result = video_load_xpm(charset40_british_xpm);
        break;
      case A2LANG_FR:
        result = video_load_xpm(charset40_french_xpm);
        break;
      case A2LANG_DE:
        result = video_load_xpm(charset40_german_xpm);
        break;
      case A2LANG_US:  // fall-through
      default:
        // character bitmap for IIe and enhanced
        result = video_load_xpm(charset40_xpm);
    }
  }

  if (result) {
    /* correct character set bitmaps should be 128x128 (single language) or
     * 256x128 for the Euro-ROMs with alternative language */
    if (((result->h != 128) && (result->h != 256)) || (result->w != 128)) {
      printf("ERROR: loaded character set has an unexpected size: %ix%i\n",
             result->w, result->h);
    }

    // enable second language support when charset has the double height (256
    // instead of 128 pixels)
    multi_language_charset = (result->h == 256);
    printf("Charset supports a second language: %s\n",
           multi_language_charset ? "YES" : "NO");
  }
  return result;
}

// All globally accessible functions are below this line

auto video_apparently_dirty() noexcept -> bool {
  if (sw_mixed() || redrawfull || video_worker_active_) {
    return true;
  }
  uint32_t address = (sw_hires() && !sw_text())
                         ? (0x20U << (displaypage2 ? 1 : 0))
                         : (0x4U << (displaypage2 ? 1 : 0));
  uint32_t length = (sw_hires() && !sw_text()) ? 0x20 : 0x4;
  while ((length--) != 0U) {
    if ((*(memdirty + (address++)) & 2) != 0) {
      return true;
    }
  }

  bool char_flashing = false;

  // Scan visible text page for any flashing chars
  if ((sw_text() || sw_mixed()) && (alt_char_set_offset == 0)) {
    uint8_t* pnMemText = mem_get_main_ptr(0x400 << (displaypage2 ? 1 : 0));

    // Scan 8 long-lines of 120 chars (at 128 char offsets):
    // . Skip 8-char holes in TEXT
    for (uint32_t y = 0; y < 8; y++) {
      for (uint32_t x = 0; x < 40 * 3; x++) {
        uint8_t ch = pnMemText[(y * 128) + x];
        if ((ch >= 0x40) && (ch <= 0x7F)) {
          char_flashing = true;
          break;
        }
      }
    }
  }

  if (char_flashing) {
    return true;
  }
  return false;
}

auto video_benchmark() -> void {
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));

  int loop = 0;
  auto* mem32 = reinterpret_cast<uint32_t*>(mem);
  for (loop = 4096; loop < 6144; loop++) {
    *(mem32 + loop) =
        (((loop & 1) ^ ((loop & 0x40) >> 6)) != 0) ? 0x14141414 : 0xAAAAAAAA;
  }
  for (loop = 6144; loop < 8192; loop++) {
    *(mem32 + loop) =
        (((loop & 1) ^ ((loop & 0x40) >> 6)) != 0) ? 0xAAAAAAAA : 0x14141414;
  }

  uint32_t totaltextfps = 0;
  video_mode = VF_TEXT;
  memset(mem + 0x400, 0x14, 0x400);
  video_redraw_screen();
  auto milliseconds = get_tick_count_ms();
  while (get_tick_count_ms() == milliseconds) {
    ;
  }
  milliseconds = get_tick_count_ms();
  uint32_t cycle = 0;
  do {
    if ((cycle & 1) != 0) {
      memset(mem + 0x400, 0x14, 0x400);
    } else {
      memcpy(mem + 0x400, mem + (((cycle & 2) != 0) ? 0x4000 : 0x6000), 0x400);
    }
    video_refresh_screen();
    if (cycle++ >= 3) {
      cycle = 0;
    }
    totaltextfps++;
  } while (get_tick_count_ms() - milliseconds < 1000);

  uint32_t totalhiresfps = 0;
  video_mode = VF_HIRES;
  memset(mem + 0x2000, 0x14, 0x2000);
  video_redraw_screen();
  milliseconds = get_tick_count_ms();
  while (get_tick_count_ms() == milliseconds) {
    ;
  }
  milliseconds = get_tick_count_ms();
  cycle = 0;
  do {
    if ((cycle & 1) != 0) {
      memset(mem + 0x2000, 0x14, 0x2000);
    } else {
      memcpy(mem + 0x2000, mem + (((cycle & 2) != 0) ? 0x4000 : 0x6000),
             0x2000);
    }
    video_refresh_screen();
    if (cycle++ >= 3) {
      cycle = 0;
    }
    totalhiresfps++;
  } while (get_tick_count_ms() - milliseconds < 1000);

  cpu_setup_benchmark();
  uint32_t totalmhz10 = 0;
  milliseconds = get_tick_count_ms();
  while (get_tick_count_ms() == milliseconds) {
    ;
  }
  milliseconds = get_tick_count_ms();
  cycle = 0;
  do {
    static_cast<void>(cpu_execute(100000));
    totalmhz10++;
  } while (get_tick_count_ms() - milliseconds < 1000);

  if ((cpu_get_registers()->pc < 0x300) || (cpu_get_registers()->pc > 0x400)) {
    printf(
        "The emulator has detected a problem while running the CPU "
        "benchmark.\n");

    bool error = false;
    uint16_t lastpc = 0x300;
    int loop = 0;
    while ((loop < 10000) && !error) {
      cpu_setup_benchmark();
      static_cast<void>(cpu_execute(loop));
      if ((cpu_get_registers()->pc < 0x300) ||
          (cpu_get_registers()->pc > 0x400)) {
        error = true;
      } else {
        lastpc = cpu_get_registers()->pc;
        ++loop;
      }
    }
    if (error) {
      printf(
          "The emulator experienced an error %u clock cycles into the CPU "
          "benchmark.\n",
          static_cast<unsigned>(loop));
      printf("Prior to the error, the program counter was at $%04X.\n",
             static_cast<unsigned>(lastpc));
      printf(" After the error, it had jumped to $%04X.\n",
             static_cast<unsigned>(cpu_get_registers()->pc));
    } else {
      printf(
          "The emulator was unable to locate the exact point of the error.\n");
    }
  }

  uint32_t realisticfps = 0;
  memset(mem + 0x2000, 0xAA, 0x2000);
  video_redraw_screen();
  milliseconds = get_tick_count_ms();
  while (get_tick_count_ms() == milliseconds) {
    ;
  }
  milliseconds = get_tick_count_ms();
  cycle = 0;
  do {
    if (realisticfps < 10) {
      int cycles = 100000;
      while (cycles > 0) {
        uint32_t executedcycles = cpu_execute(static_cast<uint32_t>(103));
        cycles -= executedcycles;
        video_update_vbl(0);
      }
    }
    if ((cycle & 1) != 0) {
      memset(mem + 0x2000, 0xAA, 0x2000);
    } else {
      memcpy(mem + 0x2000, mem + (((cycle & 2) != 0) ? 0x4000 : 0x6000),
             0x2000);
    }
    video_refresh_screen();
    if (cycle++ >= 3) {
      cycle = 0;
    }
    realisticfps++;
  } while (get_tick_count_ms() - milliseconds < 1000);
  printf("Pure Video FPS:\t%u hires, %u text\n", totalhiresfps, totaltextfps);
  printf("Pure CPU MHz:\t%u.%u%s\n\n", (totalmhz10 / 10), (totalmhz10 % 10),
         (is_apple2() ? " (6502" : ""));
  printf("EXPECTED AVERAGE VIDEO GAME PERFORMANCE:\t%u FPS\n\n", realisticfps);
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
}

auto video_check_mode(uint16_t /*unused*/, uint16_t address, uint8_t /*unused*/,
                      uint8_t /*unused*/, uint32_t executed_cycles) -> uint8_t {
  address &= 0xFF;
  if (address == 0x7F) {
    return mem_read_floating_bus(sw_dhires() ? 1 : 0, executed_cycles);
  }

  bool result = false;
  switch (address) {
    case 0x1A:
      result = sw_text();
      break;
    case 0x1B:
      result = sw_mixed();
      break;
    case 0x1D:
      result = sw_hires();
      break;
    case 0x1E:
      result = alt_char_set_offset != 0;
      break;
    case 0x1F:
      result = sw_80col();
      break;
    default:
      break;
  }
  return (mem_read_floating_bus(executed_cycles) & 0x7F) | (result ? 0x80 : 0);
}

auto video_check_page(bool force) -> void {
  if ((displaypage2 != sw_page2()) &&
      (force || (emul_msec - lastpageflip > 500))) {
    displaypage2 = sw_page2();
    video_refresh_screen();
    lastpageflip = emul_msec;
  }
}

auto video_check_vbl(uint16_t /*unused*/, uint16_t /*unused*/,
                     uint8_t /*unused*/, uint8_t /*unused*/,
                     uint32_t executed_cycles) -> uint8_t {
  bool vbl_bar = false;
  static_cast<void>(video_get_scanner_address(&vbl_bar, executed_cycles));
  uint8_t r = mem_read_floating_bus(executed_cycles);
  return static_cast<uint8_t>((r & ~0x80) | (vbl_bar ? 0x80 : 0));
}

auto video_destroy() -> void {
  {
    video_worker_terminate_ = true;
    video_cv.notify_all();
    if (video_worker_active_) {
      if (video_worker_thread_.joinable()) {
        video_worker_thread_.join();
      }
    }
    video_worker_active_ = false;
  }

  vidlastmem.reset();
  if (device_bitmap) {
    video_destroy_surface(device_bitmap);
  }
  device_bitmap = nullptr;

  if (origscreen) {
    video_destroy_surface(origscreen);
  }
  origscreen = nullptr;

  if (status_surface) {
    video_destroy_surface(status_surface);
  }
  status_surface = nullptr;
  status_panel_was_visible = false;

  if (source_bitmap) {
    video_destroy_surface(source_bitmap);
  }
  source_bitmap = nullptr;

  if (logo_bitmap && (assets == nullptr || logo_bitmap != assets->splash)) {
    video_destroy_surface(logo_bitmap);
  }
  logo_bitmap = nullptr;

  if (charset40) {
    video_destroy_surface(charset40);
  }
  charset40 = nullptr;

  if (font_sfc && (assets == nullptr || font_sfc != assets->font)) {
    video_destroy_surface(font_sfc);
  }
  font_sfc = nullptr;
}

auto video_display_logo() -> void {
  VideoRect drect{};
  VideoRect srect{};

  if (!logo_bitmap) {
    return;
  }

  // Clear logo destination if needed, but normally we just stretch to it
  srect.x = srect.y = 0;
  srect.w = logo_bitmap->w;
  srect.h = logo_bitmap->h;

  drect.x = drect.y = 0;
  drect.w = SCREEN_WIDTH;   // Standard output width
  drect.h = SCREEN_HEIGHT;  // Standard output height

  if (device_bitmap) {
    video_soft_stretch(logo_bitmap, &srect, device_bitmap, &drect);
  }
}

auto video_has_refreshed() noexcept -> bool {
  bool result = hasrefreshed;
  hasrefreshed = false;
  return result;
}

auto video_initialize() -> void {
  static bool mutex_initialized = false;
  if (!mutex_initialized) {
    mutex_initialized = true;
  }

  vidlastmem.reset(static_cast<uint8_t*>(malloc(0x10000)));
  if (vidlastmem) {
    memset(vidlastmem.get(), 0, 0x10000);
  }

  if (assets != nullptr) {
    logo_bitmap = assets->splash;
    if (font_sfc == nullptr) {
      font_sfc = assets->font;
    }
  }

  create_identity_palette();

  for (int index = DARK_RED; index < NUM_COLOR_PALETTE; index++) {
    customcolors[index - DARK_RED] =
        RGB(framebufferinfo[index].r, framebufferinfo[index].g,
            framebufferinfo[index].b);
  }

  video_init_buffers();
  video_reset_state();

  if (!singlethreaded) {
    video_init_worker();
  }
}

static auto video_next_scheduled_update_ = std::chrono::system_clock::now();
auto video_set_next_scheduled_update() -> void {
  if (!singlethreaded) {
    video_next_scheduled_update_ = std::chrono::system_clock::now();
    std::this_thread::yield();
  }
}

static auto video_worker_thread_func() -> void {
  while (!video_worker_terminate_) {
    std::unique_lock<std::mutex> lck(video_worker_mutex);
    video_cv.wait_until(lck, video_next_scheduled_update_, []() -> bool {
      return video_worker_refresh_.load() || video_worker_terminate_.load();
    });
    if (video_worker_terminate_) {
      break;
    }
    if (video_worker_refresh_) {
      video_perform_refresh();
      video_worker_refresh_ = false;
      std::this_thread::yield();
    }
  }
}

auto video_init_worker() -> bool {
  if (video_worker_active_ && video_worker_thread_.joinable()) {
    return true;
  }
  if (video_worker_thread_.joinable()) {
    video_worker_thread_.join();
  }
  video_worker_terminate_ = false;
  video_worker_active_ = true;
  try {
    video_worker_thread_ = std::thread(video_worker_thread_func);
  } catch (...) {
    // If failed to start, revert to singlethreaded
    std::cerr << "FAILED to start video worker; reverting to single-threaded "
                 "video updating..."
              << '\n';
    singlethreaded = true;
    video_worker_active_ = false;
  }
  return true;
}

auto video_realize_palette() -> void {}

static bool rendering_enabled = true;

auto video_set_rendering_enabled(bool enabled) -> void {
  rendering_enabled = enabled;
}

auto video_is_rendering_enabled() noexcept -> bool {
  return rendering_enabled;
}

auto video_redraw_screen() -> void {
  redrawfull = true;
  video_refresh_screen(0, true);
}

static auto video_update_output_buffer(int y_start, int y_end) -> void {
  VideoSurface dst{};
  dst.pixels = reinterpret_cast<uint8_t*>(video_output);
  dst.w = SCREEN_WIDTH;
  dst.h = SCREEN_HEIGHT;
  dst.pitch = SCREEN_WIDTH * 4;
  dst.bpp = 4;

  if (!device_bitmap) {
    return;
  }

  const int clamped_start = std::max(0, y_start);
  const int clamped_end = std::min(SCREEN_HEIGHT, y_end);
  if (clamped_start < clamped_end) {
    const VideoRect s = {0, clamped_start, SCREEN_WIDTH,
                         clamped_end - clamped_start};
    video_soft_stretch(device_bitmap, &s, &dst, &s);
  }

  // If status panel is visible, overlay it
  if (status_cycle > 0 && show_leds && status_surface) {
    const VideoRect ss = {0, 0, STATUS_PANEL_W, STATUS_PANEL_H};
    const VideoRect ds = {
        SCREEN_WIDTH - STATUS_PANEL_W - status_panel_margin,
        SCREEN_HEIGHT - STATUS_PANEL_H - status_panel_margin,
        STATUS_PANEL_W,
        STATUS_PANEL_H,
    };
    video_soft_stretch(status_surface, &ss, &dst, &ds);
  }
}

auto video_render_without_overlay() -> const uint32_t* {
  const std::lock_guard<std::recursive_mutex> lock(video_draw_mutex);
  if (!device_bitmap) {
    return nullptr;
  }
  VideoSurface dst{};
  dst.pixels = reinterpret_cast<uint8_t*>(video_output_without_overlay);
  dst.w = SCREEN_WIDTH;
  dst.h = SCREEN_HEIGHT;
  dst.pitch = SCREEN_WIDTH * 4;
  dst.bpp = 4;
  video_soft_stretch(device_bitmap, nullptr, &dst, nullptr);
  return video_output_without_overlay;
}

auto video_perform_refresh() -> void {
  const std::lock_guard<std::recursive_mutex> lock(video_draw_mutex);

  displaypage2_latched = displaypage2;
  vidmode_latched = video_mode;

  if (system_state.mode == app_mode_debug) {
    if (!redrawfull) {
      return;
    }
    if (debug_video_mode > 0) {
      vidmode_latched = debug_video_mode;
      displaypage2_latched = (debug_video_mode & VF_PAGE2) > 0;
      debug_video_mode = 0;
    }
  }

  uint8_t* addr = framebufferbits;
  int pitch = SCREEN_WIDTH;
  create_frame_offset_table(addr, pitch);

  const int page2_shift = displaypage2_latched ? 1 : 0;
  if (singlethreaded) {
    hires_bank1 = mem_get_aux_ptr(0x2000 << page2_shift);
    hires_bank0 = mem_get_main_ptr(0x2000 << page2_shift);
    text_bank1 = mem_get_aux_ptr(0x0400 << page2_shift);
    text_bank0 = mem_get_main_ptr(0x0400 << page2_shift);
  } else {
    // One-level pipelining to allow CPU emulation to run concurrently without
    // display glitches.
    memcpy(display_pipeline_, mem_get_aux_ptr(0x2000 << page2_shift), 0x2000);
    memcpy(display_pipeline_ + 0x2000, mem_get_main_ptr(0x2000 << page2_shift),
           0x2000);
    memcpy(display_pipeline_ + 0x4000, mem_get_aux_ptr(0x0400 << page2_shift),
           0x0400);
    memcpy(display_pipeline_ + 0x4400, mem_get_main_ptr(0x0400 << page2_shift),
           0x0400);

    hires_bank1 = reinterpret_cast<uint8_t*>(display_pipeline_);
    hires_bank0 = reinterpret_cast<uint8_t*>(display_pipeline_) + 0x2000;
    text_bank1 = reinterpret_cast<uint8_t*>(display_pipeline_) + 0x4000;
    text_bank0 = reinterpret_cast<uint8_t*>(display_pipeline_) + 0x4400;
  }
  memset(celldirty, 0, static_cast<size_t>(40 * 32));
  UpdateFunc update = nullptr;
  if (swl_text()) {
    update = swl_80col() ? update_80col_cell : update_40col_cell;
  } else if (swl_hires()) {
    update =
        (swl_dhires() && swl_80col()) ? update_dhires_cell : update_hires_cell;
  } else {
    update =
        (swl_dhires() && swl_80col()) ? update_dlores_cell : update_lores_cell;
  }

  bool anydirty = redrawfull || text_flash_flag;
  int dirty_y_min = redrawfull ? 0 : SCREEN_HEIGHT;
  int dirty_y_max = redrawfull ? SCREEN_HEIGHT : 0;
  constexpr int cell_row_height = 16;
  // VT_COLOR_TVEMU hires vertical mixing writes 2 scanlines above and below
  // each modified HGR scanline.
  constexpr int tvemu_hires_bleed = 2;
  const bool tvemu_hires_top =
      (videotype == VT_COLOR_TVEMU && !swl_text() && swl_hires());
  const int top_bleed = tvemu_hires_top ? tvemu_hires_bleed : 0;

  int y = 0;
  int ypixel = 0;
  while (y < 20) {
    int offset = ((y & 7) << 7) + ((y >> 3) * 40);
    int x = 0;
    int xpixel = 0;
    bool row_dirty = false;
    while (x < 40) {
      const bool updated = update(x, y, xpixel, ypixel, offset + x);
      celldirty[x][y] = updated ? 1 : 0;
      row_dirty = row_dirty || updated;
      ++x;
      xpixel += 14;
    }
    if (row_dirty) {
      anydirty = true;
      dirty_y_min = std::min(dirty_y_min, ypixel - top_bleed);
      dirty_y_max = std::max(dirty_y_max, ypixel + cell_row_height + top_bleed);
    }
    ++y;
    ypixel += cell_row_height;
  }

  if (swl_mixed()) {
    update = swl_80col() ? update_80col_cell : update_40col_cell;
  }
  const int bottom_bleed =
      (tvemu_hires_top && !swl_mixed()) ? tvemu_hires_bleed : 0;

  while (y < 24) {
    int offset = ((y & 7) << 7) + ((y >> 3) * 40);
    int x = 0;
    int xpixel = 0;
    bool row_dirty = false;
    while (x < 40) {
      const bool updated = update(x, y, xpixel, ypixel, offset + x);
      celldirty[x][y] = updated ? 1 : 0;
      row_dirty = row_dirty || updated;
      ++x;
      xpixel += 14;
    }
    if (row_dirty) {
      anydirty = true;
      dirty_y_min = std::min(dirty_y_min, ypixel - bottom_bleed);
      dirty_y_max =
          std::max(dirty_y_max, ypixel + cell_row_height + bottom_bleed);
    }
    ++y;
    ypixel += cell_row_height;
  }

  if (anydirty) {
    text_flash_flag = false;
  }

  if (status_cycle > 0) {
    status_cycle--;
  }

  const bool status_now_visible =
      (status_cycle > 0 && show_leds && status_surface != nullptr);
  if (status_panel_was_visible && !status_now_visible) {
    // Re-convert the rows under the status panel so erasing it restores
    // the underlying Apple II picture.
    const int panel_top =
        std::max(0, SCREEN_HEIGHT - STATUS_PANEL_H - status_panel_margin);
    const int panel_bottom =
        std::min(SCREEN_HEIGHT, SCREEN_HEIGHT - status_panel_margin);
    dirty_y_min = std::min(dirty_y_min, panel_top);
    dirty_y_max = std::max(dirty_y_max, panel_bottom);
  }
  status_panel_was_visible = status_now_visible;

  // Update final output buffer
  video_update_output_buffer(dirty_y_min, dirty_y_max);

  frame_generation.fetch_add(1);
  frame_ready = true;

  set_last_drawn_image();
  redrawfull = false;
  hasrefreshed = true;
}

auto video_reinitialize() -> void {
  create_identity_palette();
  video_init_buffers();
  redrawfull = true;
}

auto video_refresh_screen(uint32_t redraw_whole_screen_video_mode /* =0*/,
                          bool redraw_whole_screen /* =false*/) -> void {
  if (!rendering_enabled && !redraw_whole_screen) {
    return;
  }
  // If multithreaded, tell thread to do it; otherwise, do it in this thread
  if (redraw_whole_screen) {
    debug_video_mode = redraw_whole_screen_video_mode;
    redrawfull = true;
  }
  if (video_worker_active_) {
    {
      std::lock_guard<std::mutex> lock(video_worker_mutex);
      video_worker_refresh_ = true;
    }
    video_cv.notify_one();
  } else {
    // If singlethreaded just call the refresh here.
    video_perform_refresh();
    hasrefreshed = true;
  }
}

auto video_reset_state() -> void {
  alt_char_set_offset = 0;
  displaypage2 = false;
  video_mode = VF_TEXT;
  text_flash_state = false;
  text_flash_flag = false;
  text_flash_cnt = 0;
  status_panel_was_visible = false;
  redrawfull = true;
}

auto video_set_mode(uint16_t /*unused*/, uint16_t address, uint8_t write,
                    uint8_t /*unused*/, uint32_t executed_cycles) -> uint8_t {
  (void)write;

  address &= 0xFF;
  int oldvalue = alt_char_set_offset +
                 static_cast<int>(video_mode & ~(VF_MASK2 | VF_PAGE2));
  switch (address) {
    case 0x00:
      video_mode &= ~VF_MASK2;
      break;
    case 0x01:
      video_mode |= VF_MASK2;
      break;
    case 0x0C:
      if (!is_apple2()) {
        video_mode &= ~VF_80COL;
      }
      break;
    case 0x0D:
      if (!is_apple2()) {
        video_mode |= VF_80COL;
      }
      break;
    case 0x0E:
      if (!is_apple2()) {
        alt_char_set_offset = 0;
      }
      break;
    case 0x0F:
      if (!is_apple2()) {
        alt_char_set_offset = 256;
      }
      break;
    case 0x50:
      video_mode &= ~VF_TEXT;
      break;
    case 0x51:
      video_mode |= VF_TEXT;
      break;
    case 0x52:
      video_mode &= ~VF_MIXED;
      break;
    case 0x53:
      video_mode |= VF_MIXED;
      break;
    case 0x54:
      video_mode &= ~VF_PAGE2;
      break;
    case 0x55:
      video_mode |= VF_PAGE2;
      break;
    case 0x56:
      video_mode &= ~VF_HIRES;
      break;
    case 0x57:
      video_mode |= VF_HIRES;
      break;
    case 0x5E:
      if (!is_apple2()) {
        video_mode |= VF_DHIRES;
      }
      break;
    case 0x5F:
      if (!is_apple2()) {
        video_mode &= ~VF_DHIRES;
      }
      break;
    default:
      break;
  }
  if (sw_mask2()) {
    video_mode &= ~VF_PAGE2;
  }
  if (oldvalue != alt_char_set_offset +
                      static_cast<int>(video_mode & ~(VF_MASK2 | VF_PAGE2))) {
    graphicsmode = !sw_text();
    redrawfull = true;
    video_refresh_screen();
  }

  if (displaypage2 != sw_page2()) {
    displaypage2 = sw_page2();
    redrawfull = true;
    video_refresh_screen();
  }

  return mem_read_floating_bus(executed_cycles);
}

static uint32_t video_cycles_in_frame = 0;
auto video_update_vbl(uint32_t cycles_this_frame) -> void {
  video_cycles_in_frame += cycles_this_frame;
  while (video_cycles_in_frame >= system_state.clks_per_frame) {
    video_cycles_in_frame -= system_state.clks_per_frame;
    video_refresh_screen();
    video_update_flash();
  }
}

// Called at 60Hz (every 16.666ms)
auto video_update_flash() -> void {
  text_flash_cnt++;
  if (text_flash_cnt == 60 / 6) {  // Flash rate = 6Hz (every 166ms)
    text_flash_cnt = 0;
    text_flash_state = !text_flash_state;

    if (sw_text() || sw_mixed()) {
      text_flash_flag = true;
    }
  }
}

auto video_get_sw_80col() noexcept -> bool { return sw_80col(); }

auto video_get_sw_dhires() noexcept -> bool { return sw_dhires(); }

auto video_get_sw_hires() noexcept -> bool { return sw_hires(); }

auto video_get_sw_80store() noexcept -> bool { return sw_mask2(); }

auto video_get_sw_mixed() noexcept -> bool { return sw_mixed(); }

auto video_get_sw_page2() noexcept -> bool { return sw_page2(); }

auto video_get_sw_text() noexcept -> bool { return sw_text(); }

auto video_get_sw_alt_charset() noexcept -> bool {
  return alt_char_set_offset != 0;
}

//===========================================================================
auto video_get_snapshot(SsIoVideo* ss) noexcept -> uint32_t {
  if (!ss) {
    return 1;
  }
  ss->alt_char_set = (alt_char_set_offset != 0) ? 1 : 0;
  ss->vid_mode = video_mode;
  return 0;
}

auto video_set_snapshot(const SsIoVideo* ss) noexcept -> uint32_t {
  if (!ss) {
    return 1;
  }
  alt_char_set_offset = (ss->alt_char_set == 0) ? 0 : 256;
  video_mode = ss->vid_mode;

  graphicsmode = !sw_text();
  displaypage2 = sw_page2();

  return 0;
}

auto video_get_scanner_address(bool* vbl_bar_out,
                               const uint32_t executed_cycles) noexcept
    -> uint16_t {
  if (system_state.clks_per_frame == 0) {
    return 0;
  }
  // get video scanner position
  int cycles =
      (video_cycles_in_frame + executed_cycles) % system_state.clks_per_frame;

  // machine state switches
  int hires = (sw_hires() && !sw_text()) ? 1 : 0;
  int page2 = sw_page2() ? 1 : 0;
  int n80Store = mem_get_80store() ? 1 : 0;

  // calculate video parameters according to display standard
  int scan_lines =
      system_state.video_scanner_ntsc ? ntsc_scan_lines : pal_scan_lines;

  // calculate horizontal scanning state
  int h_clock =
      (cycles + h_pe_clock) % h_clocks;    // which horizontal scanning clock
  int h_state = h_clock_0_state + h_clock;  // H state bits
  if (h_clock >= h_preset_clock) {         // check for horizontal preset
    h_state -= 1;  // correct for state preset (two 0 states)
  }
  int hbit0 = (h_state >> 0) & 1;
  int hbit1 = (h_state >> 1) & 1;
  int hbit2 = (h_state >> 2) & 1;
  int hbit3 = (h_state >> 3) & 1;
  int hbit4 = (h_state >> 4) & 1;
  int hbit5 = (h_state >> 5) & 1;

  // calculate vertical scanning state
  int v_line = cycles / h_clocks;       // which vertical scanning line
  int v_state = v_line_0_state + v_line;  // V state bits
  if ((v_line >= v_preset_line)) {  // check for previous vertical state preset
    v_state -= scan_lines;         // compensate for preset
  }
  int vbita = (v_state >> 0) & 1;
  int vbitb = (v_state >> 1) & 1;
  int vbitc = (v_state >> 2) & 1;
  int vbit0 = (v_state >> 3) & 1;
  int vbit1 = (v_state >> 4) & 1;
  int vbit2 = (v_state >> 5) & 1;
  int vbit3 = (v_state >> 6) & 1;
  int vbit4 = (v_state >> 7) & 1;

  // calculate scanning memory address
  if (sw_hires() && sw_mixed() && ((vbit4 & vbit2) != 0)) {
    // The softswitch for this is $c053 for mixed, $c052 for fill (no text on
    // bottom).
    hires = 0;  // (address is in text memory)
  }

  int addend0 = 0x68;  // 1            1            0            1
  int addend1 = (hbit5 << 5) | (hbit4 << 4) | (hbit3 << 3);
  int addend2 = (vbit4 << 6) | (vbit3 << 5) | (vbit4 << 4) | (vbit3 << 3);
  int sum = (addend0 + addend1 + addend2) & (0x0F << 3);

  int address = 0;
  address |= hbit0 << 0;  // a0
  address |= hbit1 << 1;  // a1
  address |= hbit2 << 2;  // a2
  address |= sum;       // a3 - aa6
  address |= vbit0 << 7;  // a7
  address |= vbit1 << 8;  // a8
  address |= vbit2 << 9;  // a9
  address |= ((hires != 0) ? vbita : (1 ^ (page2 & (1 ^ n80Store))))
             << 10;                                                  // a10
  address |= ((hires != 0) ? vbitb : (page2 & (1 ^ n80Store))) << 11;  // a11
  if (hires != 0) {                                                  // hires?
    // Y: insert hires only address bits
    address |= vbitc << 12;                             // a12
    address |= (1 ^ (page2 & (1 ^ n80Store))) << 13;  // a13
    address |= (page2 & (1 ^ n80Store)) << 14;        // a14
  } else {
    // N: text, so no higher address bits unless Apple ][, not Apple //e
    if (is_apple2() &&            // Apple ][?
        (h_pe_clock <= h_clock) &&  // Y: HBL?
        (h_clock <= (h_clocks - 1))) {
      address |= 1 << 12;  // Y: a12 (add $1000 to address!)
    }
  }

  // RDVBLBAR is VBL inverted: the Apple IIe Technical Reference (p. 170) has
  // $C019 below 128 only while the IOU blanks, which is lines 192-261.
  if (vbl_bar_out != nullptr) {
    *vbl_bar_out = (vbit4 & vbit3) == 0;
  }
  return static_cast<uint16_t>(address);
}

auto video_get_vbl(const uint32_t executed_cycles) noexcept -> bool {
  if (system_state.clks_per_frame == 0) {
    return false;
  }
  // get cycles within current frame
  int cycles =
      (video_cycles_in_frame + executed_cycles) % system_state.clks_per_frame;

  // Apple II NTSC: 262 lines, 65 cycles per line.
  // Visible area: lines 0-191. VBL: lines 192-261.
  // VBL starts at cycle 192 * 65 = 12480.

  return (cycles >= 12480);
}

// NOLINTEND(bugprone-branch-clone, bugprone-misplaced-widening-cast, bugprone-switch-missing-default-case, cppcoreguidelines-no-malloc)
