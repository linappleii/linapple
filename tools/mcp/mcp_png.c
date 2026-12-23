/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_png.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zconf.h>
#include <zlib.h>

#include "mcp_buf.h"

enum {
  be32_shift_24 = 24U,
  be32_shift_16 = 16U,
  be32_shift_8 = 8U,
  byte_mask = 0xFFU,
  be32_byte_3 = 3,
  rgb_channels = 3U,
  png_max_chunk_len = 0x7FFFFFFFU,
  png_ihdr_len = 13,
  ihdr_color_type_idx = 9,
  ihdr_compression_idx = 10,
  ihdr_filter_idx = 11,
  ihdr_interlace_idx = 12,
};

static void write_be32(uint8_t* dst, uint32_t v) {
  dst[0] = (uint8_t)((v >> be32_shift_24) & byte_mask);
  dst[1] = (uint8_t)((v >> be32_shift_16) & byte_mask);
  dst[2] = (uint8_t)((v >> be32_shift_8) & byte_mask);
  dst[be32_byte_3] = (uint8_t)(v & byte_mask);
}

static bool append_png_chunk(McpBuf* png, const char type[4],
                             const uint8_t* data, uint32_t len) {
  uint8_t header[8];
  write_be32(header, len);
  memcpy(header + 4, type, 4U);

  uLong crc = crc32(0L, Z_NULL, 0);
  crc = crc32(crc, (const Bytef*)type, 4U);
  if (len > 0 && data != NULL) {
    crc = crc32(crc, (const Bytef*)data, (uInt)len);
  }

  uint8_t crc_bytes[4];
  write_be32(crc_bytes, (uint32_t)crc);

  return mcp_buf_append_bytes(png, header, sizeof(header)) &&
         (len == 0 || mcp_buf_append_bytes(png, data, len)) &&
         mcp_buf_append_bytes(png, crc_bytes, sizeof(crc_bytes));
}

bool mcp_png_encode_rgb24_b64(const uint8_t* rgb, size_t rgb_len, int width,
                              int height, McpBuf* out) {
  if (rgb == NULL || out == NULL || width <= 0 || height <= 0) {
    return false;
  }
  if ((size_t)width > (SIZE_MAX - 1U) / rgb_channels) {
    return false;
  }
  const size_t row_bytes = (size_t)width * rgb_channels;
  if ((size_t)height > SIZE_MAX / (row_bytes + 1U)) {
    return false;
  }
  const size_t expected = row_bytes * (size_t)height;
  if (rgb_len < expected) {
    return false;
  }

  /* Prepend filter byte 0 (None) to each scanline. */
  const size_t raw_size = (row_bytes + 1U) * (size_t)height;
  if (raw_size > (size_t)UINT32_MAX) {
    return false;
  }
  uint8_t* raw = (uint8_t*)malloc(raw_size);
  if (raw == NULL) {
    return false;
  }
  for (int y = 0; y < height; ++y) {
    uint8_t* dst = raw + ((size_t)y * (row_bytes + 1U));
    dst[0] = 0;
    memcpy(dst + 1, rgb + ((size_t)y * row_bytes), row_bytes);
  }

  uLongf comp_len = compressBound((uLong)raw_size);
  uint8_t* comp = (uint8_t*)malloc((size_t)comp_len);
  if (comp == NULL) {
    free(raw);
    return false;
  }

  int zres = compress2(comp, &comp_len, raw, (uLong)raw_size, Z_BEST_SPEED);
  free(raw);
  if (zres != Z_OK || comp_len > png_max_chunk_len) {
    free(comp);
    return false;
  }

  McpBuf png;
  mcp_buf_init(&png);
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  uint8_t ihdr[png_ihdr_len];
  write_be32(ihdr, (uint32_t)width);
  write_be32(ihdr + 4, (uint32_t)height);
  ihdr[8] = 8;                    /* bit depth */
  ihdr[ihdr_color_type_idx] = 2;  /* color type: truecolor RGB */
  ihdr[ihdr_compression_idx] = 0; /* compression */
  ihdr[ihdr_filter_idx] = 0;      /* filter */
  ihdr[ihdr_interlace_idx] = 0;   /* interlace */

  bool ok = mcp_buf_append_bytes(&png, sig, sizeof(sig)) &&
            append_png_chunk(&png, "IHDR", ihdr, sizeof(ihdr)) &&
            append_png_chunk(&png, "IDAT", comp, (uint32_t)comp_len) &&
            append_png_chunk(&png, "IEND", NULL, 0U) &&
            mcp_base64_encode((const uint8_t*)png.data, png.len, out);

  free(comp);
  mcp_buf_free(&png);
  return ok;
}
