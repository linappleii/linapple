/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>

#include "mcp_buf.h"

/* Transforms a raw control-socket screen JSON response into:
   - structured_out: JSON object with mode, text_lines, highlights, graphics
   - png_b64_out: base64 PNG string (empty in text-only modes) */
bool mcp_screen_build_observation(const char* ctrl_json, McpBuf* structured_out,
                                  McpBuf* png_b64_out, McpBuf* err_out);
