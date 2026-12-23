/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>
#include <stdio.h>

#include "mcp_buf.h"
#include "mcp_states.h"

#define MCP_PROTOCOL_VERSION "2026-07-28"
#define MCP_SERVER_NAME "linapple-mcp"
#define MCP_SERVER_VERSION "0.1.0"

typedef struct McpServer {
  const char* socket_path;
  McpStateStore states;
} McpServer;

bool mcp_server_init(McpServer* srv, const char* socket_path,
                     const char* states_dir);

/* Handles one MCP 2026-07-28 JSON-RPC 2.0 request.
   header_version may be NULL/empty for stdio transport.
   Writes the JSON-RPC response to resp_out and sets *http_status_out. */
void mcp_handle_rpc(const McpServer* srv, const char* req_json,
                    const char* header_version, McpBuf* resp_out,
                    int* http_status_out);

/* Runs the Streamable HTTP server on bind_host:port (POST /mcp, GET /health).
 */
int mcp_serve_http(const McpServer* srv, const char* bind_host, int port);

/* Runs stateless MCP 2026-07-28 over stdin/stdout. */
int mcp_serve_stdio(const McpServer* srv, FILE* in, FILE* out);
