// SPDX-License-Identifier: GPL-2.0-only

#include "util/VideoStretch.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "util/VideoSurface.h"

namespace {

// Steps through floor(i * src_w / dst_w) for i = 0, 1, 2, ... with additions
// only, because a 64-bit division per pixel is a __divdi3 call on i386.
struct SrcStep {
  int src_w;
  int dst_w;
  int x;
  int rem;
};

auto src_step_next(SrcStep& step) -> int {
  const int cur = step.x;
  step.rem += step.src_w;
  while (step.rem >= step.dst_w) {
    step.rem -= step.dst_w;
    ++step.x;
  }
  return cur;
}

constexpr uint32_t rgb565_red_mask = 0xF8U;
constexpr uint32_t rgb565_green_mask = 0xFCU;
constexpr uint32_t rgb565_byte_mask = 0xFFU;
constexpr unsigned int rgb565_red_shift_in = 16U;
constexpr unsigned int rgb565_green_shift_in = 8U;
constexpr unsigned int rgb565_red_shift_out = 8U;
constexpr unsigned int rgb565_green_shift_out = 3U;
constexpr unsigned int rgb565_blue_shift_out = 3U;

constexpr auto pack_rgb565(uint32_t rgb) noexcept -> uint16_t {
  return static_cast<uint16_t>(
      (((rgb >> rgb565_red_shift_in) & rgb565_red_mask)
       << rgb565_red_shift_out) |
      (((rgb >> rgb565_green_shift_in) & rgb565_green_mask)
       << rgb565_green_shift_out) |
      ((rgb & rgb565_byte_mask) >> rgb565_blue_shift_out));
}

auto unpack_rgb565(uint16_t pixel) noexcept -> uint32_t {
  constexpr uint32_t r5_mask = 0x1FU;
  constexpr uint32_t g6_mask = 0x3FU;
  constexpr unsigned int r5_shift = 11U;
  constexpr unsigned int g6_shift = 5U;
  const uint32_t r5 = (static_cast<uint32_t>(pixel) >> r5_shift) & r5_mask;
  const uint32_t g6 = (static_cast<uint32_t>(pixel) >> g6_shift) & g6_mask;
  const uint32_t b5 = static_cast<uint32_t>(pixel) & r5_mask;
  const uint32_t r8 = (r5 << 3U) | (r5 >> 2U);
  const uint32_t g8 = (g6 << 2U) | (g6 >> 4U);
  const uint32_t b8 = (b5 << 3U) | (b5 >> 2U);
  return (r8 << rgb565_red_shift_in) | (g8 << rgb565_green_shift_in) | b8;
}

}  // namespace

template <typename T>
static auto copy_row(const T* src, int src_w, T* dst, int dst_x, int dst_w,
                     int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] = src[i];
      }
    }
    return;
  }
  // Exactly 2x and fully on the surface: the common zoomed case, without the
  // per-pixel stepping and clipping.
  if (dst_w == 2 * src_w && dst_x >= 0 && dst_x + dst_w <= max_w) {
    T* out = dst + dst_x;
    for (int i = 0; i < src_w; ++i) {
      *out++ = src[i];
      *out++ = src[i];
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = src[src_x];
    }
  }
}

template <typename T>
static auto copy_row_or(const T* src, int src_w, T* dst, int dst_x, int dst_w,
                        int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] |= src[i];
      }
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] |= src[src_x];
    }
  }
}

static auto copy_row1(const uint8_t* src, int src_w, uint8_t* dst, int dst_x,
                      int dst_w, int max_w) -> void {
  copy_row(src, src_w, dst, dst_x, dst_w, max_w);
}
static auto copy_row2(const uint16_t* src, int src_w, uint16_t* dst, int dst_x,
                      int dst_w, int max_w) -> void {
  copy_row(src, src_w, dst, dst_x, dst_w, max_w);
}
static auto copy_row4(const uint32_t* src, int src_w, uint32_t* dst, int dst_x,
                      int dst_w, int max_w) -> void {
  copy_row(src, src_w, dst, dst_x, dst_w, max_w);
}
static auto copy_row_or1(const uint8_t* src, int src_w, uint8_t* dst, int dst_x,
                         int dst_w, int max_w) -> void {
  copy_row_or(src, src_w, dst, dst_x, dst_w, max_w);
}
static auto copy_row_or2(const uint16_t* src, int src_w, uint16_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  copy_row_or(src, src_w, dst, dst_x, dst_w, max_w);
}
static auto copy_row_or4(const uint32_t* src, int src_w, uint32_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  copy_row_or(src, src_w, dst, dst_x, dst_w, max_w);
}

static uint32_t palette_lut[256] = {};
static uint16_t palette_lut16[256] = {};
static const VideoColor* last_palette = nullptr;

static auto update_palette_lut(const VideoColor* palette) -> void {
  if (!palette) {
    return;
  }
  if (palette == last_palette) {
    return;
  }

  for (int i = 0; i < 256; ++i) {
    const uint32_t rgb = (static_cast<uint32_t>(palette[i].r) << 16) |
                         (static_cast<uint32_t>(palette[i].g) << 8) |
                         static_cast<uint32_t>(palette[i].b);
    palette_lut[i] = rgb;
    palette_lut16[i] = pack_rgb565(rgb);
  }
  last_palette = palette;
}

static auto copy_row4to2(const uint32_t* src, int src_w, uint16_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      const int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] = pack_rgb565(src[i]);
      }
    }
    return;
  }
  if (dst_w == 2 * src_w && dst_x >= 0 && dst_x + dst_w <= max_w) {
    uint16_t* out = dst + dst_x;
    for (int i = 0; i < src_w; ++i) {
      const uint16_t c = pack_rgb565(src[i]);
      *out++ = c;
      *out++ = c;
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = pack_rgb565(src[src_x]);
    }
  }
}

static auto copy_row1to2(const uint8_t* src, int src_w, uint16_t* dst,
                         int dst_x, int dst_w, int max_w,
                         const VideoColor* palette) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  update_palette_lut(palette);
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      const int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] = palette_lut16[src[i]];
      }
    }
    return;
  }
  if (dst_w == 2 * src_w && dst_x >= 0 && dst_x + dst_w <= max_w) {
    uint16_t* out = dst + dst_x;
    for (int i = 0; i < src_w; ++i) {
      const uint16_t c = palette_lut16[src[i]];
      *out++ = c;
      *out++ = c;
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = palette_lut16[src[src_x]];
    }
  }
}

static auto copy_row3to2(const uint8_t* src, int src_w, uint16_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      const auto src_idx = static_cast<size_t>(src_x) * 3U;
      const uint32_t rgb = (static_cast<uint32_t>(src[src_idx]) << 16) |
                           (static_cast<uint32_t>(src[src_idx + 1]) << 8) |
                           static_cast<uint32_t>(src[src_idx + 2]);
      dst[cur_x] = pack_rgb565(rgb);
    }
  }
}

static auto copy_row2to4(const uint16_t* src, int src_w, uint32_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      const int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] = unpack_rgb565(src[i]);
      }
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = unpack_rgb565(src[src_x]);
    }
  }
}

static auto copy_row_or1to2(const uint8_t* src, int src_w, uint16_t* dst,
                            int dst_x, int dst_w, int max_w,
                            const VideoColor* palette) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  update_palette_lut(palette);
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      const int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] |= palette_lut16[src[i]];
      }
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] |= palette_lut16[src[src_x]];
    }
  }
}

static auto copy_row_or3to2(const uint8_t* src, int src_w, uint16_t* dst,
                            int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      const auto src_idx = static_cast<size_t>(src_x) * 3U;
      const uint32_t rgb = (static_cast<uint32_t>(src[src_idx]) << 16) |
                           (static_cast<uint32_t>(src[src_idx + 1]) << 8) |
                           static_cast<uint32_t>(src[src_idx + 2]);
      dst[cur_x] |= pack_rgb565(rgb);
    }
  }
}

static auto copy_row_or4to2(const uint32_t* src, int src_w, uint16_t* dst,
                            int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      const int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] |= pack_rgb565(src[i]);
      }
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    const int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] |= pack_rgb565(src[src_x]);
    }
  }
}

static auto copy_row1to4(const uint8_t* src, int src_w, uint32_t* dst,
                         int dst_x, int dst_w, int max_w,
                         const VideoColor* palette) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  update_palette_lut(palette);
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] = palette_lut[src[i]];
      }
    }
    return;
  }
  if (dst_w == 2 * src_w && dst_x >= 0 && dst_x + dst_w <= max_w) {
    uint32_t* out = dst + dst_x;
    for (int i = 0; i < src_w; ++i) {
      const uint32_t c = palette_lut[src[i]];
      *out++ = c;
      *out++ = c;
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = palette_lut[src[src_x]];
    }
  }
}

static auto copy_row_or1to4(const uint8_t* src, int src_w, uint32_t* dst,
                            int dst_x, int dst_w, int max_w,
                            const VideoColor* palette) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  update_palette_lut(palette);
  if (src_w == dst_w) {
    for (int i = 0; i < dst_w; ++i) {
      int cur_x = dst_x + i;
      if (cur_x >= 0 && cur_x < max_w) {
        dst[cur_x] |= palette_lut[src[i]];
      }
    }
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] |= palette_lut[src[src_x]];
    }
  }
}

static auto copy_row3(const uint8_t* src, int src_w, uint8_t* dst, int dst_x,
                      int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      const auto dst_idx = static_cast<size_t>(cur_x) * 3U;
      const auto src_idx = static_cast<size_t>(src_x) * 3U;
      dst[dst_idx] = src[src_idx];
      dst[dst_idx + 1] = src[src_idx + 1];
      dst[dst_idx + 2] = src[src_idx + 2];
    }
  }
}

static auto copy_row3to4(const uint8_t* src, int src_w, uint32_t* dst,
                         int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      const auto src_idx = static_cast<size_t>(src_x) * 3U;
      uint32_t r = src[src_idx];
      uint32_t g = src[src_idx + 1];
      uint32_t b = src[src_idx + 2];
      dst[cur_x] = (r << 16) | (g << 8) | b;
    }
  }
}

static auto copy_row_or3to4(const uint8_t* src, int src_w, uint32_t* dst,
                            int dst_x, int dst_w, int max_w) -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      const auto src_idx = static_cast<size_t>(src_x) * 3U;
      uint32_t r = src[src_idx];
      uint32_t g = src[src_idx + 1];
      uint32_t b = src[src_idx + 2];
      dst[cur_x] |= (r << 16) | (g << 8) | b;
    }
  }
}

static auto copy8mono(const uint8_t* src, int src_w, uint8_t* dst, int dst_x,
                      int dst_w, int max_w, uint8_t fgbrush, uint8_t bgbrush)
    -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = (src[src_x] != 0) ? fgbrush : bgbrush;
    }
  }
}

static auto copy8mono4(const uint8_t* src, int src_w, uint32_t* dst, int dst_x,
                       int dst_w, int max_w, uint32_t fgbrush, uint32_t bgbrush)
    -> void {
  if (dst_w <= 0 || src_w <= 0 || !src || !dst) {
    return;
  }
  if (dst_x >= max_w || dst_x + dst_w <= 0) {
    return;
  }
  SrcStep step{src_w, dst_w, 0, 0};
  for (int i = 0; i < dst_w; ++i) {
    int src_x = src_step_next(step);
    if (src_x >= src_w) {
      src_x = src_w - 1;
    }
    int cur_x = dst_x + i;
    if (cur_x >= 0 && cur_x < max_w) {
      dst[cur_x] = (src[src_x] != 0) ? fgbrush : bgbrush;
    }
  }
}

static inline auto clip_source_rect(VideoSurfaceView src, VideoRect* rect)
    -> bool {
  if (src.pixels == nullptr || rect == nullptr) {
    return false;
  }
  if (rect->x + rect->w <= 0 || rect->y + rect->h <= 0) {
    return false;
  }
  if (rect->x < 0) {
    rect->w += rect->x;
    rect->x = 0;
  }
  if (rect->y < 0) {
    rect->h += rect->y;
    rect->y = 0;
  }
  if (rect->x >= src.w || rect->y >= src.h) {
    return false;
  }
  if (rect->x + rect->w > src.w) {
    rect->w = src.w - rect->x;
  }
  if (rect->y + rect->h > src.h) {
    rect->h = src.h - rect->y;
  }
  return (rect->w > 0 && rect->h > 0);
}

template <typename RowOp>
static auto video_soft_stretch_impl(VideoSurfaceView src,
                                    const VideoRect* srcrect,
                                    VideoSurfaceView dst,
                                    const VideoRect* dstrect, RowOp row_op,
                                    bool reuse_rows = false) -> int {
  // A palette can change, or a new one take a freed one's address.
  last_palette = nullptr;
  if (!src.pixels || !dst.pixels) {
    return -1;
  }

  VideoRect full_src = srcrect ? *srcrect : VideoRect{0, 0, src.w, src.h};
  VideoRect full_dst = dstrect ? *dstrect : VideoRect{0, 0, dst.w, dst.h};

  if (full_dst.h <= 0 || full_src.h <= 0 || full_dst.w <= 0 ||
      full_src.w <= 0) {
    return -1;
  }

  if (!clip_source_rect(src, &full_src)) {
    return 0;
  }

  const int sbpp = src.bpp;
  // When scaling up, consecutive destination rows come from the same source
  // row. If row_op only depends on the source, copy the finished row instead.
  const int seg_x0 = std::max(full_dst.x, 0);
  const int seg_x1 = std::min(full_dst.x + full_dst.w, dst.w);
  const size_t seg_bytes =
      seg_x1 > seg_x0 ? static_cast<size_t>(seg_x1 - seg_x0) * dst.bpp : 0;
  int prev_src_row = -1;
  const uint8_t* prev_dst_row = nullptr;
  for (int row_idx = 0; row_idx < full_dst.h; ++row_idx) {
    int cur_dst_row = full_dst.y + row_idx;
    if (cur_dst_row < 0 || cur_dst_row >= dst.h) {
      continue;
    }

    int cur_src_row =
        full_src.y +
        static_cast<int>((static_cast<int64_t>(row_idx) * full_src.h) /
                         full_dst.h);
    if (cur_src_row < 0 || cur_src_row >= src.h) {
      continue;
    }

    uint8_t* srcp = src.pixels +
                    (static_cast<ptrdiff_t>(cur_src_row) * src.pitch) +
                    (static_cast<ptrdiff_t>(full_src.x) * sbpp);
    uint8_t* dst_row_base =
        dst.pixels + (static_cast<ptrdiff_t>(cur_dst_row) * dst.pitch);

    if (reuse_rows && cur_src_row == prev_src_row && seg_bytes > 0) {
      const size_t off = static_cast<size_t>(seg_x0) * dst.bpp;
      std::memcpy(dst_row_base + off, prev_dst_row + off, seg_bytes);
      continue;
    }
    row_op(srcp, full_src.w, dst_row_base, full_dst.x, full_dst.w, dst.w);
    prev_src_row = cur_src_row;
    prev_dst_row = dst_row_base;
  }

  return 0;
}

auto video_soft_stretch(VideoSurfaceView src, const VideoRect* srcrect,
                        VideoSurfaceView dst, const VideoRect* dstrect) -> int {
  return video_soft_stretch_impl(
      src, srcrect, dst, dstrect,
      [&](uint8_t* srcp, int src_w, uint8_t* dst_row_base, int dst_x, int dst_w,
          int max_w) -> void {
        switch (dst.bpp) {
          case 1:
            copy_row1(srcp, src_w, dst_row_base, dst_x, dst_w, max_w);
            break;
          case 2: {
            auto* dst16 = reinterpret_cast<uint16_t*>(dst_row_base);
            switch (src.bpp) {
              case 1:
                copy_row1to2(srcp, src_w, dst16, dst_x, dst_w, max_w,
                             src.palette);
                break;
              case 2:
                copy_row2(reinterpret_cast<uint16_t*>(srcp), src_w, dst16,
                          dst_x, dst_w, max_w);
                break;
              case 3:
                copy_row3to2(srcp, src_w, dst16, dst_x, dst_w, max_w);
                break;
              case 4:
                copy_row4to2(reinterpret_cast<uint32_t*>(srcp), src_w, dst16,
                             dst_x, dst_w, max_w);
                break;
              default:
                break;
            }
            break;
          }
          case 3:
            copy_row3(srcp, src_w, dst_row_base, dst_x, dst_w, max_w);
            break;
          case 4: {
            auto* dst32 = reinterpret_cast<uint32_t*>(dst_row_base);
            switch (src.bpp) {
              case 1:
                copy_row1to4(srcp, src_w, dst32, dst_x, dst_w, max_w,
                             src.palette);
                break;
              case 2:
                copy_row2to4(reinterpret_cast<uint16_t*>(srcp), src_w, dst32,
                             dst_x, dst_w, max_w);
                break;
              case 3:
                copy_row3to4(srcp, src_w, dst32, dst_x, dst_w, max_w);
                break;
              case 4:
                copy_row4(reinterpret_cast<uint32_t*>(srcp), src_w, dst32,
                          dst_x, dst_w, max_w);
                break;
              default:
                break;
            }
            break;
          }
          default:
            break;
        }
      },
      true);
}

auto video_soft_stretch_mono8(VideoSurfaceView src, const VideoRect* srcrect,
                              VideoSurfaceView dst, const VideoRect* dstrect,
                              uint32_t fgbrush, uint32_t bgbrush) -> int {
  return video_soft_stretch_impl(
      src, srcrect, dst, dstrect,
      [&](uint8_t* srcp, int src_w, uint8_t* dst_row_base, int dst_x, int dst_w,
          int max_w) -> void {
        if (src.bpp == 1 && dst.bpp == 4) {
          copy8mono4(srcp, src_w, reinterpret_cast<uint32_t*>(dst_row_base),
                     dst_x, dst_w, max_w, fgbrush, bgbrush);
        } else if (dst.bpp == 1) {
          copy8mono(srcp, src_w, dst_row_base, dst_x, dst_w, max_w,
                    static_cast<uint8_t>(fgbrush),
                    static_cast<uint8_t>(bgbrush));
        }
      });
}

auto video_soft_stretch_or(VideoSurfaceView src, const VideoRect* srcrect,
                           VideoSurfaceView dst, const VideoRect* dstrect)
    -> int {
  return video_soft_stretch_impl(
      src, srcrect, dst, dstrect,
      [&](uint8_t* srcp, int src_w, uint8_t* dst_row_base, int dst_x, int dst_w,
          int max_w) -> void {
        switch (dst.bpp) {
          case 1:
            copy_row_or1(srcp, src_w, dst_row_base, dst_x, dst_w, max_w);
            break;
          case 2: {
            auto* dst16 = reinterpret_cast<uint16_t*>(dst_row_base);
            switch (src.bpp) {
              case 1:
                copy_row_or1to2(srcp, src_w, dst16, dst_x, dst_w, max_w,
                                src.palette);
                break;
              case 2:
                copy_row_or2(reinterpret_cast<uint16_t*>(srcp), src_w, dst16,
                             dst_x, dst_w, max_w);
                break;
              case 3:
                copy_row_or3to2(srcp, src_w, dst16, dst_x, dst_w, max_w);
                break;
              case 4:
                copy_row_or4to2(reinterpret_cast<uint32_t*>(srcp), src_w, dst16,
                                dst_x, dst_w, max_w);
                break;
              default:
                break;
            }
            break;
          }
          case 3:
            copy_row3(srcp, src_w, dst_row_base, dst_x, dst_w, max_w);
            break;
          case 4: {
            auto* dst32 = reinterpret_cast<uint32_t*>(dst_row_base);
            switch (src.bpp) {
              case 1:
                copy_row_or1to4(srcp, src_w, dst32, dst_x, dst_w, max_w,
                                src.palette);
                break;
              case 3:
                copy_row_or3to4(srcp, src_w, dst32, dst_x, dst_w, max_w);
                break;
              case 4:
                copy_row_or4(reinterpret_cast<uint32_t*>(srcp), src_w, dst32,
                             dst_x, dst_w, max_w);
                break;
              default:
                break;
            }
            break;
          }
          default:
            break;
        }
      });
}

VideoSurface* font_sfc = nullptr;

auto fonts_initialization() -> bool { return true; }

auto fonts_termination() -> void {
  if (font_sfc != nullptr) {
    video_destroy_surface(font_sfc);
    font_sfc = nullptr;
  }
}

auto font_print(int x, int y, const char* text, VideoSurfaceView surface,
                double kx, double ky) -> void {
  int i = 0;
  int c = 0;
  VideoRect s{};
  VideoRect d{};

  if (font_sfc == nullptr || text == nullptr || surface.pixels == nullptr ||
      y >= surface.h) {
    return;
  }

  for (i = 0; text[i] != 0; i++) {
    int row = 0;
    c = static_cast<uint8_t>(text[i]);

    if (c > 127) {
      c = '?';
    }

    row = c / chars_in_row;

    s.x = ((c - (row * chars_in_row)) * (font_size_x + 1)) + 1;
    s.y = (row * (font_size_y + 1)) + 1;
    s.h = font_size_y;
    s.w = font_size_x;

    d.x = static_cast<int>(x + (i * font_size_x * kx));
    d.y = y;
    d.w = static_cast<int>(s.w * kx);
    d.h = static_cast<int>(s.h * ky);

    if (d.x >= surface.w) {
      break;
    }
    if (d.x + d.w <= 0 || d.y + d.h <= 0) {
      continue;
    }
    video_soft_stretch_or(font_sfc, &s, surface, &d);
  }
}

auto font_print_right(int x, int y, const char* text, VideoSurfaceView surface,
                      double kx, double ky) -> void {
  if (text == nullptr) {
    return;
  }
  const auto offset = static_cast<int>(strlen(text) * font_size_x * kx);
  font_print(x - offset, y, text, surface, kx, ky);
}

auto font_print_centered(int x, int y, const char* text,
                         VideoSurfaceView surface, double kx, double ky)
    -> void {
  if (text == nullptr) {
    return;
  }
  const auto offset = static_cast<int>(strlen(text) * font_size_x * kx / 2.0);
  font_print(x - offset, y, text, surface, kx, ky);
}

auto surface_fader(VideoSurface* surface, float red_factor, float green_factor,
                   float blue_factor, float alpha_factor, const VideoRect* r)
    -> void {
  (void)alpha_factor;
  (void)r;
  int i = 0;
  VideoColor* colors = nullptr;

  if (!surface || surface->bpp != 1) {
    return;
  }

  colors = surface->palette.data();
  for (i = 0; i < 256; i++) {
    colors[i].r = static_cast<uint8_t>(colors[i].r * red_factor);
    colors[i].g = static_cast<uint8_t>(colors[i].g * green_factor);
    colors[i].b = static_cast<uint8_t>(colors[i].b * blue_factor);
  }
}

auto putpixel(VideoSurfaceView surface, int x, int y, uint32_t pixel) -> void {
  if (surface.pixels == nullptr || x < 0 || x >= surface.w || y < 0 ||
      y >= surface.h) {
    return;
  }

  uint8_t* p = surface.pixels + (static_cast<ptrdiff_t>(y) * surface.pitch) +
               (static_cast<ptrdiff_t>(x) * surface.bpp);

  switch (surface.bpp) {
    case 1:
      *p = static_cast<uint8_t>(pixel);
      break;
    case 2:
      *reinterpret_cast<uint16_t*>(p) = static_cast<uint16_t>(pixel);
      break;
    case 4:
      *reinterpret_cast<uint32_t*>(p) = pixel;
      break;
    default:
      break;
  }
}

auto rectangle(VideoSurfaceView surface, int x, int y, int w, int h,
               uint32_t pixel) -> void {
  if (surface.pixels == nullptr) {
    return;
  }
  int i = 0;

  for (i = 0; i < w; i++) {
    putpixel(surface, x + i, y, pixel);
    putpixel(surface, x + i, y + h, pixel);
  }
  for (i = 0; i <= h; i++) {
    putpixel(surface, x, y + i, pixel);
    putpixel(surface, x + w, y + i, pixel);
  }
}

auto fill_rectangle(VideoSurfaceView surface, int x, int y, int w, int h,
                    uint32_t pixel) -> void {
  if (surface.pixels == nullptr || w <= 0 || h <= 0) {
    return;
  }
  const int x_start = std::max(0, x);
  const int y_start = std::max(0, y);
  const int x_end = std::min(surface.w, x + w);
  const int y_end = std::min(surface.h, y + h);

  for (int cy = y_start; cy < y_end; ++cy) {
    for (int cx = x_start; cx < x_end; ++cx) {
      putpixel(surface, cx, cy, pixel);
    }
  }
}
