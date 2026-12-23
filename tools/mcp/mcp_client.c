/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_client.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h> /* IWYU pragma: keep */
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include "mcp_buf.h"

enum {
  max_ctrl_response_bytes = 8 * 1024 * 1024,
  socket_timeout_secs = 90,
};

static bool write_all(int fd, const char* data, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
    if (n > 0) {
      off += (size_t)n;
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      return false;
    }
  }
  return true;
}

bool mcp_control_call(const char* socket_path, const char* req_json,
                      McpBuf* resp_out, McpBuf* err_out) {
  mcp_buf_clear(resp_out);
  if (socket_path == NULL || socket_path[0] == '\0') {
    mcp_buf_append_str(err_out, "control socket path not configured");
    return false;
  }

  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  size_t plen = strlen(socket_path);
  if (plen >= sizeof(addr.sun_path)) {
    mcp_buf_append_str(err_out, "control socket path too long");
    return false;
  }

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    mcp_buf_append_str(err_out, "socket() failed: ");
    mcp_buf_append_str(err_out, strerror(errno));
    return false;
  }

  struct timeval tv;
  tv.tv_sec = socket_timeout_secs;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, socket_path, plen + 1U);

  if (connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
    mcp_buf_append_str(err_out, "connect to LinApple control socket failed: ");
    mcp_buf_append_str(err_out, strerror(errno));
    close(fd);
    return false;
  }

  McpBuf line;
  mcp_buf_init(&line);
  mcp_buf_append_str(&line, req_json);
  mcp_buf_append_char(&line, '\n');
  if (line.oom || line.data == NULL) {
    mcp_buf_append_str(err_out, "out of memory formatting control request");
    mcp_buf_free(&line);
    close(fd);
    return false;
  }

  if (!write_all(fd, line.data, line.len)) {
    mcp_buf_append_str(err_out, "write to control socket failed: ");
    mcp_buf_append_str(err_out, strerror(errno));
    mcp_buf_free(&line);
    close(fd);
    return false;
  }
  mcp_buf_free(&line);

  char chunk[4096];
  for (;;) {
    ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n == 0) {
      break;
    }
    if (n < 0) {
      mcp_buf_append_str(err_out, "read from control socket failed: ");
      mcp_buf_append_str(err_out, strerror(errno));
      close(fd);
      return false;
    }
    if ((size_t)n > (size_t)max_ctrl_response_bytes - resp_out->len) {
      mcp_buf_append_str(err_out, "control response exceeds maximum size");
      close(fd);
      return false;
    }
    size_t prev_len = resp_out->len;
    if (!mcp_buf_append_bytes(resp_out, chunk, (size_t)n)) {
      mcp_buf_append_str(err_out, "out of memory reading control response");
      close(fd);
      return false;
    }
    char* nl = memchr(resp_out->data + prev_len, '\n', (size_t)n);
    if (nl != NULL) {
      *nl = '\0';
      resp_out->len = (size_t)(nl - resp_out->data);
      break;
    }
  }
  close(fd);

  if (resp_out->len == 0) {
    mcp_buf_append_str(err_out, "empty response from LinApple control socket");
    return false;
  }

  bool ok = false;
  if (!mcp_json_get_bool(resp_out->data, "ok", &ok) || !ok) {
    McpBuf ctrl_err;
    mcp_buf_init(&ctrl_err);
    if (mcp_json_get_string(resp_out->data, "error", &ctrl_err) &&
        ctrl_err.len > 0) {
      mcp_buf_append_str(err_out, "linapple: ");
      mcp_buf_append_str(err_out, ctrl_err.data);
    } else {
      mcp_buf_append_str(err_out, "linapple control socket returned error");
    }
    mcp_buf_free(&ctrl_err);
    return false;
  }
  return true;
}
