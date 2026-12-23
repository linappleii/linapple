/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>

#include "mcp_buf.h"

/* Sends a single JSON request line to LinApple's Unix domain --control-socket
   and reads the JSON response line into resp_out. Checks "ok":true. */
bool mcp_control_call(const char* socket_path, const char* req_json,
                      McpBuf* resp_out, McpBuf* err_out);
