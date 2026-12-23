/* SPDX-License-Identifier: GPL-2.0-only */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mcp_protocol.h"

enum {
  default_http_port = 8965,
  min_http_port = 1,
  max_http_port = 65535,
  decimal_base = 10,
};

static bool default_states_dir(char* out, size_t out_size) {
  int n = -1;
  const char* xdg = getenv("XDG_STATE_HOME");
  if (xdg != NULL && xdg[0] != '\0') {
    n = snprintf(out, out_size, "%s/linapple-mcp/states", xdg);
    return n >= 0 && (size_t)n < out_size;
  }
  const char* home = getenv("HOME");
  if (home != NULL && home[0] != '\0') {
    n = snprintf(out, out_size, "%s/.local/state/linapple-mcp/states", home);
    return n >= 0 && (size_t)n < out_size;
  }
  n = snprintf(out, out_size, "/tmp/linapple-mcp-states-%lu",
               (unsigned long)geteuid());
  return n >= 0 && (size_t)n < out_size;
}

static void print_help(void) {
  printf("linapple-mcp (%s) - Pure C99 MCP server for LinApple\n",
         MCP_PROTOCOL_VERSION);
  printf("Usage: linapple-mcp [options]\n");
  printf("Options:\n");
  printf(
      "  --socket <path>      Path to LinApple --control-socket "
      "(default: /tmp/linapple.sock)\n");
  printf(
      "  --host <ip>          Streamable HTTP bind IPv4 address "
      "(default: 127.0.0.1)\n");
  printf("  --port <port>        Streamable HTTP port (default: 8965)\n");
  printf("  --stdio              Run stateless MCP %s over stdin/stdout\n",
         MCP_PROTOCOL_VERSION);
  printf("  --states-dir <dir>   Sandboxed save-state directory\n");
  printf("  -h, --help           Show this help\n");
}

int main(int argc, char** argv) {
  const char* socket_path = getenv("LINAPPLE_CONTROL_SOCKET");
  if (socket_path == NULL || socket_path[0] == '\0') {
    socket_path = "/tmp/linapple.sock";
  }
  const char* bind_host = "127.0.0.1";
  int port = default_http_port;
  bool stdio_mode = false;
  char states_dir[512];
  if (!default_states_dir(states_dir, sizeof(states_dir))) {
    fprintf(stderr, "linapple-mcp: default states directory path too long\n");
    return 1;
  }

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
      print_help();
      return 0;
    }
    if (strcmp(argv[i], "--stdio") == 0) {
      stdio_mode = true;
    } else if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) {
      socket_path = argv[++i];
    } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
      bind_host = argv[++i];
    } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
      const char* port_arg = argv[++i];
      errno = 0;
      char* end = NULL;
      long parsed_port = strtol(port_arg, &end, decimal_base);
      if (errno == ERANGE || end == port_arg || *end != '\0' ||
          parsed_port < min_http_port || parsed_port > max_http_port) {
        fprintf(stderr, "linapple-mcp: invalid port '%s' (must be 1..65535)\n",
                port_arg);
        return 1;
      }
      port = (int)parsed_port;
    } else if (strcmp(argv[i], "--states-dir") == 0 && i + 1 < argc) {
      int n = snprintf(states_dir, sizeof(states_dir), "%s", argv[++i]);
      if (n < 0 || (size_t)n >= sizeof(states_dir)) {
        fprintf(stderr, "linapple-mcp: --states-dir path too long\n");
        return 1;
      }
    } else {
      fprintf(stderr, "linapple-mcp: unknown option '%s'\n", argv[i]);
      return 1;
    }
  }

  McpServer srv;
  if (!mcp_server_init(&srv, socket_path, states_dir)) {
    fprintf(stderr, "linapple-mcp: failed to initialize states dir '%s'\n",
            states_dir);
    return 1;
  }

  if (stdio_mode) {
    return mcp_serve_stdio(&srv, stdin, stdout);
  }
  return mcp_serve_http(&srv, bind_host, port);
}
