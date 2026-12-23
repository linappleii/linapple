/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mcp_buf.h"

/* Encodes an RGB24 buffer (width * height * 3 bytes) to a standard PNG image
   and appends the base64-encoded PNG to out. */
bool mcp_png_encode_rgb24_b64(const uint8_t* rgb, size_t rgb_len, int width,
                              int height, McpBuf* out);
