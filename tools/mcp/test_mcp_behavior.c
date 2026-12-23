/* SPDX-License-Identifier: GPL-2.0-only */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "mcp_buf.h"
#include "mcp_protocol.h"

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, \
              #cond);                                                   \
      abort();                                                          \
    }                                                                   \
  } while (0)

/* Black-box behavior tests for linapple-mcp (MCP 2026-07-28).
   All assertions target observable protocol responses and filesystem effects.
 */

enum {
  mock_sock_path_cap = 108,
  mock_text_rows = 24,
  mock_text_cols = 80,
  mock_mixed_row = 20,
  mock_space_cell = 0xA0,
  mock_inverse_mask = 0x3FU,
  mock_rgb_channels = 3,
  mock_red_full = 0xFF,
};

typedef struct MockLinapple {
  int listen_fd;
  char sock_path[mock_sock_path_cap];
  pthread_mutex_t mu;
  bool stop;
  const char* next_screen_mode;
  char last_cmd[4096];
  pthread_t thread;
} MockLinapple;

static bool mock_is_stopped(MockLinapple* m) {
  pthread_mutex_lock(&m->mu);
  bool stopped = m->stop;
  pthread_mutex_unlock(&m->mu);
  return stopped;
}

static void build_mock_screen_response(const char* mode, McpBuf* out) {
  uint8_t cells[mock_text_rows * mock_text_cols];
  memset(cells, mock_space_cell, sizeof(cells));

  /* Row 0: normal "HELLO " + inverse "WORLD" (0x00..0x3F). */
  const char* hello = "HELLO ";
  const size_t hello_len = strlen(hello);
  for (size_t i = 0; i < hello_len; ++i) {
    cells[i] = (uint8_t)((uint8_t)hello[i] | 0x80U);
  }
  const char* world = "WORLD";
  const size_t world_len = strlen(world);
  for (size_t i = 0; i < world_len; ++i) {
    cells[hello_len + i] = (uint8_t)((uint8_t)world[i] & mock_inverse_mask);
  }
  /* Row 20: mixed-mode prompt line "]LOOK". */
  const char* prompt = "]LOOK";
  const size_t prompt_len = strlen(prompt);
  for (size_t i = 0; i < prompt_len; ++i) {
    cells[((size_t)mock_mixed_row * (size_t)mock_text_cols) + i] =
        (uint8_t)((uint8_t)prompt[i] | 0x80U);
  }

  McpBuf cells_b64;
  mcp_buf_init(&cells_b64);
  mcp_base64_encode(cells, sizeof(cells), &cells_b64);

  uint8_t rgb[4 * 2 * mock_rgb_channels];
  memset(rgb, 0x40, sizeof(rgb));
  rgb[0] = mock_red_full;
  rgb[1] = 0x00;
  rgb[2] = 0x80;
  McpBuf rgb_b64;
  mcp_buf_init(&rgb_b64);
  mcp_base64_encode(rgb, sizeof(rgb), &rgb_b64);

  bool is_text = (strcmp(mode, "text40") == 0);
  bool is_mixed = (strcmp(mode, "hires_mixed") == 0);
  bool is_hires = !is_text;

  mcp_buf_clear(out);
  mcp_buf_append_str(out, "{\"ok\":true,\"mode\":");
  mcp_buf_append_json_cstr(out, mode);
  mcp_buf_append_str(out, ",\"is_text\":");
  mcp_buf_append_str(out, is_text ? "true" : "false");
  mcp_buf_append_str(out, ",\"is_mixed\":");
  mcp_buf_append_str(out, is_mixed ? "true" : "false");
  mcp_buf_append_str(out, ",\"is_hires\":");
  mcp_buf_append_str(out, is_hires ? "true" : "false");
  mcp_buf_append_str(
      out,
      ",\"is_dhires\":false,\"is_80col\":false,\"is_page2\":false,"
      "\"alt_charset\":false,\"cursor_x\":5,\"cursor_y\":20,"
      "\"video_mode\":\"color_standard\",\"paused\":false,\"turbo\":false,"
      "\"drives_busy\":false");
  if (is_text || is_mixed) {
    mcp_buf_append_str(out, ",\"cells_b64\":\"");
    mcp_buf_append_bytes(out, cells_b64.data, cells_b64.len);
    mcp_buf_append_char(out, '"');
  }
  if (!is_text) {
    mcp_buf_append_str(out,
                       ",\"image_width\":4,\"image_height\":2,"
                       "\"pixels_rgb24_b64\":\"");
    mcp_buf_append_bytes(out, rgb_b64.data, rgb_b64.len);
    mcp_buf_append_char(out, '"');
  }
  mcp_buf_append_str(out, "}\n");

  mcp_buf_free(&cells_b64);
  mcp_buf_free(&rgb_b64);
}

static void handle_mock_command(const MockLinapple* m, const char* buf,
                                McpBuf* resp) {
  McpBuf cmd;
  mcp_buf_init(&cmd);
  if (!mcp_json_get_string(buf, "cmd", &cmd) || cmd.data == NULL) {
    mcp_buf_append_str(resp, "{\"ok\":false,\"error\":\"missing cmd\"}\n");
    mcp_buf_free(&cmd);
    return;
  }

  if (strcmp(cmd.data, "get_screen") == 0 ||
      strcmp(cmd.data, "type_text") == 0 ||
      strcmp(cmd.data, "press_key") == 0 || strcmp(cmd.data, "wait") == 0) {
    build_mock_screen_response(m->next_screen_mode, resp);
  } else if (strcmp(cmd.data, "set_execution") == 0) {
    bool paused = false;
    bool turbo = false;
    mcp_json_get_bool(buf, "paused", &paused);
    mcp_json_get_bool(buf, "turbo", &turbo);
    mcp_buf_append_str(resp, "{\"ok\":true,\"paused\":");
    mcp_buf_append_str(resp, paused ? "true" : "false");
    mcp_buf_append_str(resp, ",\"turbo\":");
    mcp_buf_append_str(resp, turbo ? "true" : "false");
    mcp_buf_append_str(resp, "}\n");
  } else if (strcmp(cmd.data, "save_state") == 0) {
    McpBuf p;
    mcp_buf_init(&p);
    if (mcp_json_get_string(buf, "path", &p) && p.len > 0) {
      FILE* f = fopen(p.data, "wb");
      if (f != NULL) {
        fputs("MOCK_STATE", f);
        fclose(f);
        mcp_buf_append_str(resp, "{\"ok\":true}\n");
      } else {
        mcp_buf_append_str(resp, "{\"ok\":false,\"error\":\"open failed\"}\n");
      }
    }
    mcp_buf_free(&p);
  } else if (strcmp(cmd.data, "load_state") == 0 ||
             strcmp(cmd.data, "mount_disk") == 0 ||
             strcmp(cmd.data, "eject_disk") == 0 ||
             strcmp(cmd.data, "reset") == 0) {
    mcp_buf_append_str(resp, "{\"ok\":true}\n");
  } else {
    mcp_buf_append_str(resp, "{\"ok\":false,\"error\":\"unknown\"}\n");
  }
  mcp_buf_free(&cmd);
}

static void* mock_server_thread(void* arg) {
  MockLinapple* m = (MockLinapple*)arg;
  while (!mock_is_stopped(m)) {
    int cfd = accept(m->listen_fd, NULL, NULL);
    if (cfd < 0) {
      if (mock_is_stopped(m)) {
        break;
      }
      continue;
    }
    char buf[4096];
    ssize_t n = recv(cfd, buf, sizeof(buf) - 1U, 0);
    if (n <= 0) {
      close(cfd);
      continue;
    }
    buf[n] = '\0';
    char* nl = strchr(buf, '\n');
    if (nl != NULL) {
      *nl = '\0';
    }
    size_t blen = strlen(buf);
    if (blen >= sizeof(m->last_cmd)) {
      blen = sizeof(m->last_cmd) - 1U;
    }
    memcpy(m->last_cmd, buf, blen);
    m->last_cmd[blen] = '\0';

    McpBuf resp;
    mcp_buf_init(&resp);
    handle_mock_command(m, buf, &resp);
    (void)send(cfd, resp.data, resp.len, MSG_NOSIGNAL);
    mcp_buf_free(&resp);
    close(cfd);
  }
  return NULL;
}

static void start_mock(MockLinapple* m, const char* tmp_dir) {
  memset(m, 0, sizeof(*m));
  CHECK(pthread_mutex_init(&m->mu, NULL) == 0);
  m->next_screen_mode = "text40";
  snprintf(m->sock_path, sizeof(m->sock_path), "%s/mock.sock", tmp_dir);
  unlink(m->sock_path);

  m->listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
  CHECK(m->listen_fd >= 0);

  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  size_t plen = strlen(m->sock_path);
  CHECK(plen < sizeof(addr.sun_path));
  memcpy(addr.sun_path, m->sock_path, plen + 1U);
  CHECK(bind(m->listen_fd, (const struct sockaddr*)&addr, sizeof(addr)) == 0);
  CHECK(listen(m->listen_fd, 8) == 0);
  CHECK(pthread_create(&m->thread, NULL, mock_server_thread, m) == 0);
}

static void stop_mock(MockLinapple* m) {
  pthread_mutex_lock(&m->mu);
  m->stop = true;
  pthread_mutex_unlock(&m->mu);
  /* Wake up accept() cleanly. */
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd >= 0) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    size_t plen = strlen(m->sock_path);
    CHECK(plen < sizeof(addr.sun_path));
    memcpy(addr.sun_path, m->sock_path, plen + 1U);
    int conn_rc = connect(fd, (const struct sockaddr*)&addr, sizeof(addr));
    (void)conn_rc;
    close(fd);
  }
  pthread_join(m->thread, NULL);
  pthread_mutex_destroy(&m->mu);
  close(m->listen_fd);
  unlink(m->sock_path);
}

static void assert_contains(const char* hay, const char* needle) {
  if (strstr(hay, needle) == NULL) {
    fprintf(stderr, "ASSERTION FAILED: expected substring:\n  %s\nin:\n  %s\n",
            needle, hay);
    abort();
  }
}

static void assert_not_contains(const char* hay, const char* needle) {
  if (strstr(hay, needle) != NULL) {
    fprintf(stderr,
            "ASSERTION FAILED: did not expect substring:\n  %s\nin:\n  %s\n",
            needle, hay);
    abort();
  }
}

static void test_protocol_2026_07_28(const McpServer* srv) {
  McpBuf resp;
  mcp_buf_init(&resp);
  int status = 0;

  /* 1. server/discover advertises 2026-07-28. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"server/discover\","
                 "\"params\":{\"_meta\":{\"io.modelcontextprotocol/"
                 "protocolVersion\":\"2026-07-28\"}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"protocolVersion\":\"2026-07-28\"");
  assert_contains(resp.data, "\"supportedProtocolVersions\":[\"2026-07-28\"]");

  /* 2. initialize handshake returns 2026-07-28. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\","
                 "\"params\":{\"protocolVersion\":\"2026-07-28\"}}",
                 NULL, &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"protocolVersion\":\"2026-07-28\"");
  assert_contains(resp.data, "\"capabilities\":{\"tools\":{}}");

  /* 3. notifications/initialized returns 202 Accepted. */
  mcp_handle_rpc(
      srv, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}",
      NULL, &resp, &status);
  CHECK(status == 202);

  /* 4. Unsupported header version (including older 2025-11-25) is rejected
     with -32022 and HTTP 400. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/list\"}",
                 "2025-11-25", &resp, &status);
  CHECK(status == 400);
  assert_contains(resp.data, "\"code\":-32022");
  assert_contains(resp.data, "\"supported\":[\"2026-07-28\"]");

  /* 5. Valid tools/list succeeds and exposes expected tools. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\","
                 "\"params\":{\"_meta\":{\"io.modelcontextprotocol/"
                 "protocolVersion\":\"2026-07-28\"}}}",
                 NULL, &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"name\":\"get_screen\"");
  assert_contains(resp.data, "\"name\":\"type_text\"");
  assert_contains(resp.data, "\"name\":\"press_key\"");
  assert_contains(resp.data, "\"name\":\"save_state\"");
  assert_contains(resp.data, "\"name\":\"mount_disk\"");

  mcp_buf_free(&resp);
}

static void test_screen_modes(const McpServer* srv, MockLinapple* mock) {
  McpBuf resp;
  mcp_buf_init(&resp);
  int status = 0;

  /* Text-only mode: text_lines + inverse highlight, NO image block. */
  mock->next_screen_mode = "text40";
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"get_screen\",\"arguments\":{}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"mode\":\"text40\"");
  assert_contains(resp.data, "HELLO WORLD");
  assert_contains(resp.data, "\"style\":\"inverse\"");
  assert_contains(resp.data, "\"graphics\":null");
  assert_not_contains(resp.data, "\"mimeType\":\"image/png\"");

  /* Mixed Hi-Res mode: bottom text_lines + cropped graphics metadata + valid
   * PNG. */
  mock->next_screen_mode = "hires_mixed";
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"get_screen\",\"arguments\":{}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"mode\":\"hires_mixed\"");
  assert_contains(resp.data, "]LOOK");
  assert_contains(resp.data, "\"kind\":\"hires\"");
  assert_contains(resp.data, "\"native_height\":160");
  assert_contains(resp.data, "\"region\":\"top_mixed\"");
  assert_contains(resp.data, "\"mimeType\":\"image/png\"");
  /* Base64 of PNG header \x89PNG\r\n\x1a\n always begins with "iVBORw0KGgo". */
  assert_contains(resp.data, "iVBORw0KGgo");

  /* Full-screen Hi-Res mode: text_lines is null, full graphics PNG. */
  mock->next_screen_mode = "hires";
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"get_screen\",\"arguments\":{}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"text_lines\":null");
  assert_contains(resp.data, "\"native_height\":192");
  assert_contains(resp.data, "\"region\":\"full\"");
  assert_contains(resp.data, "iVBORw0KGgo");

  mcp_buf_free(&resp);
}

static void test_input_and_execution(const McpServer* srv, MockLinapple* mock) {
  McpBuf resp;
  mcp_buf_init(&resp);
  int status = 0;

  mock->next_screen_mode = "text40";

  /* press_key with standalone OPEN_APPLE modifier (no key). */
  mcp_handle_rpc(
      srv,
      "{\"jsonrpc\":\"2.0\",\"id\":20,\"method\":\"tools/call\","
      "\"params\":{\"name\":\"press_key\","
      "\"arguments\":{\"modifiers\":[\"OPEN_APPLE\"],\"hold_frames\":5}}}",
      "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_not_contains(resp.data, "\"isError\":true");
  assert_contains(mock->last_cmd, "\"OPEN_APPLE\"");

  /* set_execution pauses only when explicitly requested. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"set_execution\",\"arguments\":{"
                 "\"paused\":true}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"paused\":true");

  mcp_buf_free(&resp);
}

static void test_disk_and_savestate_sandboxing(const McpServer* srv,
                                               const char* tmp_dir) {
  McpBuf resp;
  mcp_buf_init(&resp);
  int status = 0;

  /* 1. mount_disk accepts any readable file on the host filesystem. */
  char disk_path[512];
  snprintf(disk_path, sizeof(disk_path), "%s/game.dsk", tmp_dir);
  FILE* f = fopen(disk_path, "wb");
  CHECK(f != NULL);
  fputs("DISK_BYTES", f);
  fclose(f);

  McpBuf req;
  mcp_buf_init(&req);
  mcp_buf_append_str(
      &req,
      "{\"jsonrpc\":\"2.0\",\"id\":30,\"method\":\"tools/call\","
      "\"params\":{\"name\":\"mount_disk\",\"arguments\":{\"path\":");
  mcp_buf_append_json_cstr(&req, disk_path);
  mcp_buf_append_str(&req, "}}}");

  mcp_handle_rpc(srv, req.data, "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"mounted\":true");
  mcp_buf_free(&req);

  /* Unreadable / nonexistent disk path returns tool error. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":31,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"mount_disk\","
                 "\"arguments\":{\"path\":\"/nonexistent/no_such_disk.dsk\"}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"isError\":true");

  /* 2. save_state / list_states / delete_state work inside sandbox. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":32,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"save_state\",\"arguments\":{\"name\":"
                 "\"before_vampire\"}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"saved\":true");

  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":33,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"list_states\",\"arguments\":{}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"name\":\"before_vampire\"");

  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":34,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"delete_state\",\"arguments\":{"
                 "\"name\":\"before_vampire\"}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"deleted\":true");

  /* 3. Path traversal attempts in save_state are rejected. */
  const char* bad_names[] = {
      "../escape", "/etc/passwd", "sub/dir", "..", ".hidden", "",
  };
  for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); ++i) {
    McpBuf bad_req;
    mcp_buf_init(&bad_req);
    mcp_buf_append_str(
        &bad_req,
        "{\"jsonrpc\":\"2.0\",\"id\":40,\"method\":\"tools/call\","
        "\"params\":{\"name\":\"save_state\",\"arguments\":{\"name\":");
    mcp_buf_append_json_cstr(&bad_req, bad_names[i]);
    mcp_buf_append_str(&bad_req, "}}}");
    mcp_handle_rpc(srv, bad_req.data, "2026-07-28", &resp, &status);
    CHECK(status == 200);
    assert_contains(resp.data, "\"isError\":true");
    mcp_buf_free(&bad_req);
  }

  unlink(disk_path);
  mcp_buf_free(&resp);
}

static void test_security_hardening(const McpServer* srv, MockLinapple* mock) {
  McpBuf resp;
  mcp_buf_init(&resp);
  int status = 0;

  /* 1. Empty JSON string initializes NUL terminator cleanly. */
  McpBuf empty_str;
  mcp_buf_init(&empty_str);
  CHECK(mcp_json_get_string("{\"s\":\"\"}", "s", &empty_str));
  CHECK(empty_str.data != NULL && empty_str.len == 0 &&
        empty_str.data[0] == '\0');
  mcp_buf_free(&empty_str);

  /* 2. Strict integer parsing rejects trailing garbage and overflow. */
  int parsed_int = 0;
  CHECK(!mcp_json_get_int("{\"n\":12abc}", "n", &parsed_int));
  CHECK(!mcp_json_get_int("{\"n\":1.5}", "n", &parsed_int));
  CHECK(!mcp_json_get_int("{\"n\":99999999999999999999}", "n", &parsed_int));
  CHECK(mcp_json_get_int("{\"n\":-42}", "n", &parsed_int) && parsed_int == -42);

  /* 3. Embedded \u0000 is rejected in JSON strings. */
  McpBuf nul_str;
  mcp_buf_init(&nul_str);
  CHECK(!mcp_json_get_string("{\"p\":\"/tmp/a\\u0000b\"}", "p", &nul_str));
  mcp_buf_free(&nul_str);

  /* 4. press_key modifiers re-serialize cleanly with no raw newlines and
     reject non-string array elements. */
  mock->next_screen_mode = "text40";
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":50,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"press_key\","
                 "\"arguments\":{\"modifiers\":[\n  \"OPEN_APPLE\"\n]}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_not_contains(resp.data, "\"isError\":true");
  CHECK(strchr(mock->last_cmd, '\n') == NULL);
  assert_contains(mock->last_cmd, "\"modifiers\":[\"OPEN_APPLE\"]");

  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":51,\"method\":\"tools/call\","
                 "\"params\":{\"name\":\"press_key\","
                 "\"arguments\":{\"modifiers\":[123]}}}",
                 "2026-07-28", &resp, &status);
  CHECK(status == 200);
  assert_contains(resp.data, "\"isError\":true");

  /* 5. Invalid JSON-RPC id is rejected with -32600 and id:null. */
  mcp_handle_rpc(srv,
                 "{\"jsonrpc\":\"2.0\",\"id\":{\"bad\":1},\"method\":\"ping\"}",
                 NULL, &resp, &status);
  CHECK(status == 400);
  assert_contains(resp.data, "\"id\":null");
  assert_contains(resp.data, "\"code\":-32600");

  /* 6. Stdio notification produces 0 output bytes (no stray newline/NULL). */
  FILE* in_f = tmpfile();
  FILE* out_f = tmpfile();
  CHECK(in_f != NULL && out_f != NULL);
  fputs("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n",
        in_f);
  CHECK(fseek(in_f, 0L, SEEK_SET) == 0);
  CHECK(mcp_serve_stdio(srv, in_f, out_f) == 0);
  CHECK(ftell(out_f) == 0);
  fclose(in_f);
  fclose(out_f);

  mcp_buf_free(&resp);
}

int main(void) {
  char tmp_tmpl[] = "/tmp/linapple-mcp-test-XXXXXX";
  char* tmp_dir = mkdtemp(tmp_tmpl);
  CHECK(tmp_dir != NULL);

  char states_dir[512];
  snprintf(states_dir, sizeof(states_dir), "%s/states", tmp_dir);

  MockLinapple mock;
  start_mock(&mock, tmp_dir);

  McpServer srv;
  CHECK(mcp_server_init(&srv, mock.sock_path, states_dir));

  test_protocol_2026_07_28(&srv);
  test_screen_modes(&srv, &mock);
  test_input_and_execution(&srv, &mock);
  test_disk_and_savestate_sandboxing(&srv, tmp_dir);
  test_security_hardening(&srv, &mock);

  stop_mock(&mock);
  rmdir(states_dir);
  rmdir(tmp_dir);

  printf("All linapple-mcp behavior tests passed.\n");
  return 0;
}
