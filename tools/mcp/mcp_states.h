/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>

#include "mcp_buf.h"

typedef struct McpStateStore {
  char dir[512];
} McpStateStore;

bool mcp_states_init(McpStateStore* store, const char* dir);
bool mcp_states_resolve(const McpStateStore* store, const char* name,
                        McpBuf* out_path, McpBuf* err_out);
bool mcp_states_list_json(const McpStateStore* store, McpBuf* out_json,
                          McpBuf* err_out);
bool mcp_states_delete(const McpStateStore* store, const char* name,
                       McpBuf* err_out);
