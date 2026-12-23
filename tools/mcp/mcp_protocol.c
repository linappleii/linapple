/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_protocol.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h> /* IWYU pragma: keep */
#include <unistd.h>

#include "mcp_buf.h"
#include "mcp_client.h"
#include "mcp_screen.h"
#include "mcp_states.h"

enum {
  err_parse = -32700,
  err_invalid_request = -32600,
  err_method_not_found = -32601,
  err_invalid_params = -32602,
  err_internal = -32603,
  err_unsupported_protocol = -32022,
  http_ok = 200,
  http_accepted = 202,
  http_bad_request = 400,
  http_payload_too_large = 413,
  http_not_implemented = 501,
  http_timeout_secs = 30,
  decimal_base = 10,
  max_http_body_bytes = 4 * 1024 * 1024,
  max_stdio_line_bytes = 4 * 1024 * 1024,
};

bool mcp_server_init(McpServer* srv, const char* socket_path,
                     const char* states_dir) {
  if (srv == NULL || socket_path == NULL || states_dir == NULL) {
    return false;
  }
  srv->socket_path = socket_path;
  return mcp_states_init(&srv->states, states_dir);
}

static const char* server_meta_json(void) {
  return "{\"io.modelcontextprotocol/serverInfo\":{\"name\":\"" MCP_SERVER_NAME
         "\",\"version\":\"" MCP_SERVER_VERSION "\"}}";
}

static void write_rpc_error(McpBuf* out, const char* id_raw, size_t id_len,
                            int code, const char* msg, const char* data_raw) {
  mcp_buf_clear(out);
  mcp_buf_append_str(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  if (id_raw != NULL && id_len > 0) {
    mcp_buf_append_bytes(out, id_raw, id_len);
  } else {
    mcp_buf_append_str(out, "null");
  }
  mcp_buf_append_str(out, ",\"error\":{\"code\":");
  mcp_buf_append_int(out, code);
  mcp_buf_append_str(out, ",\"message\":");
  mcp_buf_append_json_cstr(out, msg);
  if (data_raw != NULL) {
    mcp_buf_append_str(out, ",\"data\":");
    mcp_buf_append_str(out, data_raw);
  }
  mcp_buf_append_str(out, "}}");
}

static bool is_supported_protocol_version(const char* v) {
  if (v == NULL || v[0] == '\0') {
    return false;
  }
  return strcmp(v, MCP_PROTOCOL_VERSION) == 0;
}

static void write_unsupported_version(McpBuf* out, const char* id_raw,
                                      size_t id_len, const char* requested) {
  McpBuf data;
  mcp_buf_init(&data);
  mcp_buf_append_str(
      &data, "{\"supported\":[\"" MCP_PROTOCOL_VERSION "\"],\"requested\":");
  mcp_buf_append_json_cstr(&data, requested != NULL ? requested : "");
  mcp_buf_append_char(&data, '}');
  write_rpc_error(out, id_raw, id_len, err_unsupported_protocol,
                  "Unsupported protocol version", data.data);
  mcp_buf_free(&data);
}

static void write_rpc_result(McpBuf* out, const char* id_raw, size_t id_len,
                             const char* result_json) {
  mcp_buf_clear(out);
  mcp_buf_append_str(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  if (id_raw != NULL && id_len > 0) {
    mcp_buf_append_bytes(out, id_raw, id_len);
  } else {
    mcp_buf_append_str(out, "null");
  }
  mcp_buf_append_str(out, ",\"result\":");
  mcp_buf_append_str(out, result_json);
  mcp_buf_append_char(out, '}');
}

static void build_tool_error(McpBuf* out, const char* msg) {
  mcp_buf_clear(out);
  mcp_buf_append_str(out,
                     "{\"isError\":true,\"content\":[{\"type\":\"text\","
                     "\"text\":");
  mcp_buf_append_json_cstr(out, msg);
  mcp_buf_append_str(out, "}],\"_meta\":");
  mcp_buf_append_str(out, server_meta_json());
  mcp_buf_append_char(out, '}');
}

static void build_structured_tool_result(McpBuf* out, const char* structured,
                                         const char* png_b64) {
  mcp_buf_clear(out);
  mcp_buf_append_str(out, "{\"content\":[{\"type\":\"text\",\"text\":");
  mcp_buf_append_json_cstr(out, structured);
  mcp_buf_append_char(out, '}');
  if (png_b64 != NULL && png_b64[0] != '\0') {
    mcp_buf_append_str(out, ",{\"type\":\"image\",\"data\":");
    mcp_buf_append_json_cstr(out, png_b64);
    mcp_buf_append_str(out, ",\"mimeType\":\"image/png\"}");
  }
  mcp_buf_append_str(out, "],\"structuredContent\":");
  mcp_buf_append_str(out, structured);
  mcp_buf_append_str(out, ",\"_meta\":");
  mcp_buf_append_str(out, server_meta_json());
  mcp_buf_append_char(out, '}');
}

static void build_screen_tool_result(const char* ctrl_resp, McpBuf* out) {
  McpBuf structured;
  McpBuf png_b64;
  McpBuf err;
  mcp_buf_init(&structured);
  mcp_buf_init(&png_b64);
  mcp_buf_init(&err);

  if (!mcp_screen_build_observation(ctrl_resp, &structured, &png_b64, &err)) {
    build_tool_error(out,
                     err.len > 0 ? err.data : "failed to parse screen state");
  } else {
    build_structured_tool_result(out, structured.data,
                                 png_b64.len > 0 ? png_b64.data : NULL);
  }

  mcp_buf_free(&structured);
  mcp_buf_free(&png_b64);
  mcp_buf_free(&err);
}

static void append_opt_bool(McpBuf* req, const char* args, const char* key) {
  bool v = false;
  if (mcp_json_get_bool(args, key, &v)) {
    mcp_buf_append_char(req, ',');
    mcp_buf_append_json_cstr(req, key);
    mcp_buf_append_char(req, ':');
    mcp_buf_append_str(req, v ? "true" : "false");
  }
}

static void append_opt_int(McpBuf* req, const char* args, const char* key) {
  int v = 0;
  if (mcp_json_get_int(args, key, &v)) {
    mcp_buf_append_char(req, ',');
    mcp_buf_append_json_cstr(req, key);
    mcp_buf_append_char(req, ':');
    mcp_buf_append_int(req, v);
  }
}

static void append_opt_str(McpBuf* req, const char* args, const char* key) {
  McpBuf v;
  mcp_buf_init(&v);
  if (mcp_json_get_string(args, key, &v) && v.len > 0) {
    mcp_buf_append_char(req, ',');
    mcp_buf_append_json_cstr(req, key);
    mcp_buf_append_char(req, ':');
    mcp_buf_append_json_str(req, v.data, v.len);
  }
  mcp_buf_free(&v);
}

static void run_screen_control_cmd(const McpServer* srv, const char* req_json,
                                   McpBuf* result_out) {
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&resp);
  mcp_buf_init(&err);
  if (!mcp_control_call(srv->socket_path, req_json, &resp, &err)) {
    build_tool_error(result_out, err.data);
  } else {
    build_screen_tool_result(resp.data, result_out);
  }
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
}

static void tool_get_screen(const McpServer* srv, const char* args,
                            McpBuf* result_out) {
  McpBuf req;
  mcp_buf_init(&req);
  mcp_buf_append_str(&req, "{\"cmd\":\"get_screen\"");
  append_opt_bool(&req, args, "include_image");
  mcp_buf_append_char(&req, '}');
  run_screen_control_cmd(srv, req.data, result_out);
  mcp_buf_free(&req);
}

static void tool_type_text(const McpServer* srv, const char* args,
                           McpBuf* result_out) {
  McpBuf text;
  mcp_buf_init(&text);
  if (!mcp_json_get_string(args, "text", &text)) {
    build_tool_error(result_out, "type_text requires string argument 'text'");
    mcp_buf_free(&text);
    return;
  }

  McpBuf req;
  mcp_buf_init(&req);
  mcp_buf_append_str(&req, "{\"cmd\":\"type_text\",\"text\":");
  mcp_buf_append_json_str(&req, text.data != NULL ? text.data : "", text.len);
  append_opt_bool(&req, args, "press_enter");
  append_opt_bool(&req, args, "respect_caps_lock");
  append_opt_bool(&req, args, "wait_idle");
  append_opt_int(&req, args, "max_frames");
  append_opt_int(&req, args, "settle_frames");
  append_opt_bool(&req, args, "include_image");
  mcp_buf_append_char(&req, '}');
  run_screen_control_cmd(srv, req.data, result_out);

  mcp_buf_free(&req);
  mcp_buf_free(&text);
}

static void tool_press_key(const McpServer* srv, const char* args,
                           McpBuf* result_out) {
  McpBuf mods_json;
  mcp_buf_init(&mods_json);
  const char* mods_raw = NULL;
  size_t mods_len = 0;
  bool has_mods = mcp_json_find_raw(args, "modifiers", &mods_raw, &mods_len);
  if (has_mods &&
      !mcp_json_parse_string_array_to_json(args, "modifiers", &mods_json)) {
    build_tool_error(result_out,
                     "press_key 'modifiers' must be an array of strings");
    mcp_buf_free(&mods_json);
    return;
  }

  McpBuf req;
  mcp_buf_init(&req);
  mcp_buf_append_str(&req, "{\"cmd\":\"press_key\"");
  append_opt_str(&req, args, "key");
  append_opt_int(&req, args, "code");
  if (has_mods) {
    mcp_buf_append_str(&req, ",\"modifiers\":");
    mcp_buf_append_bytes(&req, mods_json.data, mods_json.len);
  }
  mcp_buf_free(&mods_json);
  append_opt_int(&req, args, "hold_frames");
  append_opt_bool(&req, args, "wait_idle");
  append_opt_int(&req, args, "max_frames");
  append_opt_int(&req, args, "settle_frames");
  append_opt_bool(&req, args, "include_image");
  mcp_buf_append_char(&req, '}');
  run_screen_control_cmd(srv, req.data, result_out);
  mcp_buf_free(&req);
}

static void tool_wait(const McpServer* srv, const char* args,
                      McpBuf* result_out) {
  McpBuf req;
  mcp_buf_init(&req);
  mcp_buf_append_str(&req, "{\"cmd\":\"wait\"");
  append_opt_int(&req, args, "frames");
  append_opt_bool(&req, args, "until_idle");
  append_opt_int(&req, args, "max_frames");
  append_opt_int(&req, args, "settle_frames");
  append_opt_bool(&req, args, "include_image");
  mcp_buf_append_char(&req, '}');
  run_screen_control_cmd(srv, req.data, result_out);
  mcp_buf_free(&req);
}

static void tool_set_execution(const McpServer* srv, const char* args,
                               McpBuf* result_out) {
  McpBuf req;
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&req);
  mcp_buf_init(&resp);
  mcp_buf_init(&err);

  mcp_buf_append_str(&req, "{\"cmd\":\"set_execution\"");
  append_opt_bool(&req, args, "paused");
  append_opt_bool(&req, args, "turbo");
  mcp_buf_append_char(&req, '}');

  if (!mcp_control_call(srv->socket_path, req.data, &resp, &err)) {
    build_tool_error(result_out, err.data);
    goto done;
  }

  bool paused = false;
  bool turbo = false;
  mcp_json_get_bool(resp.data, "paused", &paused);
  mcp_json_get_bool(resp.data, "turbo", &turbo);
  McpBuf st;
  mcp_buf_init(&st);
  mcp_buf_append_str(&st, "{\"paused\":");
  mcp_buf_append_str(&st, paused ? "true" : "false");
  mcp_buf_append_str(&st, ",\"turbo\":");
  mcp_buf_append_str(&st, turbo ? "true" : "false");
  mcp_buf_append_char(&st, '}');
  build_structured_tool_result(result_out, st.data, NULL);
  mcp_buf_free(&st);

done:
  mcp_buf_free(&req);
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
}

static void tool_list_drives(const McpServer* srv, const char* args,
                             McpBuf* result_out) {
  (void)args;
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&resp);
  mcp_buf_init(&err);

  if (!mcp_control_call(srv->socket_path, "{\"cmd\":\"list_drives\"}", &resp,
                        &err)) {
    build_tool_error(result_out, err.data);
    mcp_buf_free(&resp);
    mcp_buf_free(&err);
    return;
  }

  const char* drv_raw = NULL;
  size_t drv_len = 0;
  McpBuf st;
  mcp_buf_init(&st);
  mcp_buf_append_str(&st, "{\"drives\":");
  if (mcp_json_find_raw(resp.data, "drives", &drv_raw, &drv_len)) {
    mcp_buf_append_bytes(&st, drv_raw, drv_len);
  } else {
    mcp_buf_append_str(&st, "[]");
  }
  mcp_buf_append_char(&st, '}');
  build_structured_tool_result(result_out, st.data, NULL);

  mcp_buf_free(&st);
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
}

static void tool_mount_disk(const McpServer* srv, const char* args,
                            McpBuf* result_out) {
  McpBuf path;
  mcp_buf_init(&path);
  if (!mcp_json_get_string(args, "path", &path) || path.len == 0 ||
      memchr(path.data, '\0', path.len) != NULL) {
    build_tool_error(result_out, "mount_disk requires path");
    mcp_buf_free(&path);
    return;
  }
  if (access(path.data, R_OK) != 0) {
    McpBuf msg;
    mcp_buf_init(&msg);
    mcp_buf_append_str(&msg, "disk image not readable: ");
    mcp_buf_append_str(&msg, strerror(errno));
    build_tool_error(result_out, msg.data);
    mcp_buf_free(&msg);
    mcp_buf_free(&path);
    return;
  }

  McpBuf req;
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&req);
  mcp_buf_init(&resp);
  mcp_buf_init(&err);

  mcp_buf_append_str(&req, "{\"cmd\":\"mount_disk\",\"path\":");
  mcp_buf_append_json_str(&req, path.data, path.len);
  append_opt_int(&req, args, "slot");
  append_opt_str(&req, args, "peripheral_id");
  append_opt_int(&req, args, "unit");
  append_opt_bool(&req, args, "write_protected");
  mcp_buf_append_char(&req, '}');

  if (!mcp_control_call(srv->socket_path, req.data, &resp, &err)) {
    build_tool_error(result_out, err.data);
    goto done;
  }

  McpBuf st;
  mcp_buf_init(&st);
  mcp_buf_append_str(&st, "{\"mounted\":true,\"path\":");
  mcp_buf_append_json_str(&st, path.data, path.len);
  mcp_buf_append_char(&st, '}');
  build_structured_tool_result(result_out, st.data, NULL);
  mcp_buf_free(&st);

done:
  mcp_buf_free(&req);
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
  mcp_buf_free(&path);
}

static void tool_eject_disk(const McpServer* srv, const char* args,
                            McpBuf* result_out) {
  McpBuf req;
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&req);
  mcp_buf_init(&resp);
  mcp_buf_init(&err);

  mcp_buf_append_str(&req, "{\"cmd\":\"eject_disk\"");
  append_opt_int(&req, args, "slot");
  append_opt_str(&req, args, "peripheral_id");
  append_opt_int(&req, args, "unit");
  mcp_buf_append_char(&req, '}');
  if (!mcp_control_call(srv->socket_path, req.data, &resp, &err)) {
    build_tool_error(result_out, err.data);
  } else {
    build_structured_tool_result(result_out, "{\"ejected\":true}", NULL);
  }

  mcp_buf_free(&req);
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
}

static void tool_state_io(const McpServer* srv, const char* args,
                          const char* cmd_name, const char* result_flag,
                          const char* missing_msg, McpBuf* result_out) {
  McpBuf state_name;
  McpBuf path;
  McpBuf err;
  mcp_buf_init(&state_name);
  mcp_buf_init(&path);
  mcp_buf_init(&err);

  if (!mcp_json_get_string(args, "name", &state_name) ||
      !mcp_states_resolve(&srv->states, state_name.data, &path, &err)) {
    build_tool_error(result_out, err.len > 0 ? err.data : missing_msg);
    goto done_early;
  }

  McpBuf req;
  McpBuf resp;
  mcp_buf_init(&req);
  mcp_buf_init(&resp);
  mcp_buf_append_str(&req, "{\"cmd\":");
  mcp_buf_append_json_cstr(&req, cmd_name);
  mcp_buf_append_str(&req, ",\"path\":");
  mcp_buf_append_json_str(&req, path.data, path.len);
  mcp_buf_append_char(&req, '}');

  if (!mcp_control_call(srv->socket_path, req.data, &resp, &err)) {
    build_tool_error(result_out, err.data);
  } else {
    McpBuf st;
    mcp_buf_init(&st);
    mcp_buf_append_char(&st, '{');
    mcp_buf_append_json_cstr(&st, result_flag);
    mcp_buf_append_str(&st, ":true,\"name\":");
    mcp_buf_append_json_str(&st, state_name.data, state_name.len);
    mcp_buf_append_char(&st, '}');
    build_structured_tool_result(result_out, st.data, NULL);
    mcp_buf_free(&st);
  }
  mcp_buf_free(&req);
  mcp_buf_free(&resp);

done_early:
  mcp_buf_free(&state_name);
  mcp_buf_free(&path);
  mcp_buf_free(&err);
}

static void tool_save_state(const McpServer* srv, const char* args,
                            McpBuf* result_out) {
  tool_state_io(srv, args, "save_state", "saved", "save_state requires name",
                result_out);
}

static void tool_load_state(const McpServer* srv, const char* args,
                            McpBuf* result_out) {
  tool_state_io(srv, args, "load_state", "loaded", "load_state requires name",
                result_out);
}

static void tool_list_states(const McpServer* srv, const char* args,
                             McpBuf* result_out) {
  (void)args;
  McpBuf st;
  McpBuf err;
  mcp_buf_init(&st);
  mcp_buf_init(&err);
  if (!mcp_states_list_json(&srv->states, &st, &err)) {
    build_tool_error(result_out, err.data);
  } else {
    build_structured_tool_result(result_out, st.data, NULL);
  }
  mcp_buf_free(&st);
  mcp_buf_free(&err);
}

static void tool_delete_state(const McpServer* srv, const char* args,
                              McpBuf* result_out) {
  McpBuf state_name;
  McpBuf err;
  mcp_buf_init(&state_name);
  mcp_buf_init(&err);
  if (!mcp_json_get_string(args, "name", &state_name) ||
      !mcp_states_delete(&srv->states, state_name.data, &err)) {
    build_tool_error(result_out,
                     err.len > 0 ? err.data : "delete_state requires name");
    mcp_buf_free(&state_name);
    mcp_buf_free(&err);
    return;
  }

  McpBuf st;
  mcp_buf_init(&st);
  mcp_buf_append_str(&st, "{\"deleted\":true,\"name\":");
  mcp_buf_append_json_str(&st, state_name.data, state_name.len);
  mcp_buf_append_char(&st, '}');
  build_structured_tool_result(result_out, st.data, NULL);
  mcp_buf_free(&st);
  mcp_buf_free(&state_name);
  mcp_buf_free(&err);
}

static void tool_reset(const McpServer* srv, const char* args,
                       McpBuf* result_out) {
  bool hard = false;
  mcp_json_get_bool(args, "hard", &hard);
  const char* req = hard ? "{\"cmd\":\"reset\",\"hard\":true}"
                         : "{\"cmd\":\"reset\",\"hard\":false}";
  McpBuf resp;
  McpBuf err;
  mcp_buf_init(&resp);
  mcp_buf_init(&err);
  if (!mcp_control_call(srv->socket_path, req, &resp, &err)) {
    build_tool_error(result_out, err.data);
  } else {
    build_structured_tool_result(result_out,
                                 hard ? "{\"reset\":true,\"hard\":true}"
                                      : "{\"reset\":true,\"hard\":false}",
                                 NULL);
  }
  mcp_buf_free(&resp);
  mcp_buf_free(&err);
}

typedef void (*ToolHandler)(const McpServer* srv, const char* args,
                            McpBuf* result_out);

typedef struct ToolEntry {
  const char* name;
  ToolHandler handler;
} ToolEntry;

static void dispatch_tool(const McpServer* srv, const char* name,
                          const char* args, McpBuf* result_out) {
  static const ToolEntry tools[] = {
      {"get_screen", tool_get_screen},
      {"type_text", tool_type_text},
      {"press_key", tool_press_key},
      {"wait", tool_wait},
      {"set_execution", tool_set_execution},
      {"list_drives", tool_list_drives},
      {"mount_disk", tool_mount_disk},
      {"eject_disk", tool_eject_disk},
      {"save_state", tool_save_state},
      {"load_state", tool_load_state},
      {"list_states", tool_list_states},
      {"delete_state", tool_delete_state},
      {"reset", tool_reset},
  };
  if (args == NULL || args[0] == '\0') {
    args = "{}";
  }
  const size_t count = sizeof(tools) / sizeof(tools[0]);
  for (size_t i = 0; i < count; ++i) {
    if (strcmp(name, tools[i].name) == 0) {
      tools[i].handler(srv, args, result_out);
      return;
    }
  }

  McpBuf msg;
  mcp_buf_init(&msg);
  mcp_buf_append_str(&msg, "unknown tool: ");
  mcp_buf_append_str(&msg, name);
  build_tool_error(result_out, msg.data);
  mcp_buf_free(&msg);
}

static void append_tools_list_json(McpBuf* out) {
  static const char* const tool_entries[] = {
      "{\"name\":\"get_screen\","
      "\"description\":\"Read the current Apple II screen state. Text modes "
      "return 24 text_lines only; mixed modes return bottom 4 text_lines plus "
      "a cropped PNG of the top graphics region; full graphics modes return a "
      "full PNG.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"include_image\":{\"type\":\"boolean\",\"default\":true}}}}",

      "{\"name\":\"type_text\","
      "\"description\":\"Type printable ASCII text into the Apple II (paced "
      "across frames), optionally pressing RETURN and waiting until idle, then "
      "return the updated screen state.\","
      "\"inputSchema\":{\"type\":\"object\",\"required\":[\"text\"],"
      "\"properties\":{"
      "\"text\":{\"type\":\"string\"},"
      "\"press_enter\":{\"type\":\"boolean\",\"default\":true},"
      "\"respect_caps_lock\":{\"type\":\"boolean\",\"default\":true},"
      "\"wait_idle\":{\"type\":\"boolean\",\"default\":true},"
      "\"max_frames\":{\"type\":\"integer\",\"default\":300},"
      "\"settle_frames\":{\"type\":\"integer\",\"default\":10},"
      "\"include_image\":{\"type\":\"boolean\",\"default\":true}}}}",

      "{\"name\":\"press_key\","
      "\"description\":\"Press an Apple II native key, control combo, or "
      "standalone modifier switch. Supports RETURN, ESC, SPACE, TAB, LEFT "
      "(BACKSPACE, 0x08), RIGHT (0x15), UP (0x0B), DOWN (0x0A), DELETE (0x7F), "
      "RESET, single ASCII chars, hex codes ('0x00'..'0x7F'), and modifiers "
      "SHIFT, CTRL, OPEN_APPLE, SOLID_APPLE, REPT. Omit key to press "
      "OPEN_APPLE or SOLID_APPLE alone.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"key\":{\"type\":\"string\"},"
      "\"code\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":127},"
      "\"modifiers\":{\"type\":\"array\",\"items\":{\"type\":\"string\","
      "\"enum\":[\"SHIFT\",\"CTRL\",\"OPEN_APPLE\",\"SOLID_APPLE\",\"REPT\"]}},"
      "\"hold_frames\":{\"type\":\"integer\",\"default\":3},"
      "\"wait_idle\":{\"type\":\"boolean\",\"default\":true},"
      "\"max_frames\":{\"type\":\"integer\",\"default\":300},"
      "\"settle_frames\":{\"type\":\"integer\",\"default\":10},"
      "\"include_image\":{\"type\":\"boolean\",\"default\":true}}}}",

      "{\"name\":\"wait\","
      "\"description\":\"Wait for a fixed number of frames or until drives are "
      "idle and the screen stabilizes, then return the updated screen state.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"frames\":{\"type\":\"integer\",\"default\":60},"
      "\"until_idle\":{\"type\":\"boolean\",\"default\":true},"
      "\"max_frames\":{\"type\":\"integer\",\"default\":300},"
      "\"settle_frames\":{\"type\":\"integer\",\"default\":10},"
      "\"include_image\":{\"type\":\"boolean\",\"default\":true}}}}",

      "{\"name\":\"set_execution\","
      "\"description\":\"Pause or resume execution, or toggle turbo speed. "
      "Execution runs live in real time unless explicitly paused here.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"paused\":{\"type\":\"boolean\"},"
      "\"turbo\":{\"type\":\"boolean\"}}}}",

      "{\"name\":\"list_drives\","
      "\"description\":\"List all storage controllers and drives with mounted "
      "paths, write-protect flags, and live activity.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",

      "{\"name\":\"mount_disk\","
      "\"description\":\"Mount a disk image from any readable path on the host "
      "filesystem (defaults to Disk II drive 0).\","
      "\"inputSchema\":{\"type\":\"object\",\"required\":[\"path\"],"
      "\"properties\":{"
      "\"path\":{\"type\":\"string\"},"
      "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":7},"
      "\"peripheral_id\":{\"type\":\"string\"},"
      "\"unit\":{\"type\":\"integer\",\"default\":0},"
      "\"write_protected\":{\"type\":\"boolean\",\"default\":false}}}}",

      "{\"name\":\"eject_disk\","
      "\"description\":\"Eject the mounted disk image from a drive (defaults "
      "to Disk II drive 0).\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":7},"
      "\"peripheral_id\":{\"type\":\"string\"},"
      "\"unit\":{\"type\":\"integer\",\"default\":0}}}}",

      "{\"name\":\"save_state\","
      "\"description\":\"Save a named emulator snapshot inside the "
      "MCP-sandboxed save-state directory.\","
      "\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],"
      "\"properties\":{\"name\":{\"type\":\"string\"}}}}",

      "{\"name\":\"load_state\","
      "\"description\":\"Restore a named emulator snapshot from the "
      "MCP-sandboxed save-state directory.\","
      "\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],"
      "\"properties\":{\"name\":{\"type\":\"string\"}}}}",

      "{\"name\":\"list_states\","
      "\"description\":\"List all saved snapshots in the MCP-sandboxed "
      "save-state directory.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}",

      "{\"name\":\"delete_state\","
      "\"description\":\"Delete a named snapshot from the MCP-sandboxed "
      "save-state directory.\","
      "\"inputSchema\":{\"type\":\"object\",\"required\":[\"name\"],"
      "\"properties\":{\"name\":{\"type\":\"string\"}}}}",

      "{\"name\":\"reset\","
      "\"description\":\"Perform a warm soft reset (Ctrl+Reset) or cold hard "
      "reboot of the Apple II.\","
      "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
      "\"hard\":{\"type\":\"boolean\",\"default\":false}}}}",
  };

  mcp_buf_clear(out);
  mcp_buf_append_str(out, "{\"tools\":[");
  const size_t count = sizeof(tool_entries) / sizeof(tool_entries[0]);
  for (size_t i = 0; i < count; ++i) {
    if (i > 0) {
      mcp_buf_append_char(out, ',');
    }
    mcp_buf_append_str(out, tool_entries[i]);
  }
  mcp_buf_append_str(out, "],\"_meta\":");
  mcp_buf_append_str(out, server_meta_json());
  mcp_buf_append_char(out, '}');
}

static bool extract_meta_version(const char* params_obj, McpBuf* out) {
  const char* meta_start = NULL;
  size_t meta_len = 0;
  if (!mcp_json_find_raw(params_obj, "_meta", &meta_start, &meta_len) ||
      meta_len == 0 || *meta_start != '{') {
    return false;
  }
  McpBuf meta_copy;
  mcp_buf_init(&meta_copy);
  mcp_buf_append_bytes(&meta_copy, meta_start, meta_len);
  bool ok = mcp_json_get_string(meta_copy.data,
                                "io.modelcontextprotocol/protocolVersion", out);
  mcp_buf_free(&meta_copy);
  return ok;
}

static bool is_valid_json_id(const char* raw, size_t len) {
  if (raw == NULL || len == 0) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    if (raw[i] == '\r' || raw[i] == '\n') {
      return false;
    }
  }
  if (len == 4U && memcmp(raw, "null", 4U) == 0) {
    return true;
  }
  if (raw[0] == '"') {
    return len >= 2U && raw[len - 1U] == '"';
  }
  size_t i = 0;
  if (raw[i] == '-') {
    ++i;
  }
  if (i >= len || !isdigit((unsigned char)raw[i])) {
    return false;
  }
  while (i < len && isdigit((unsigned char)raw[i])) {
    ++i;
  }
  if (i < len && raw[i] == '.') {
    ++i;
    if (i >= len || !isdigit((unsigned char)raw[i])) {
      return false;
    }
    while (i < len && isdigit((unsigned char)raw[i])) {
      ++i;
    }
  }
  if (i < len && (raw[i] == 'e' || raw[i] == 'E')) {
    ++i;
    if (i < len && (raw[i] == '+' || raw[i] == '-')) {
      ++i;
    }
    if (i >= len || !isdigit((unsigned char)raw[i])) {
      return false;
    }
    while (i < len && isdigit((unsigned char)raw[i])) {
      ++i;
    }
  }
  return i == len;
}

void mcp_handle_rpc(const McpServer* srv, const char* req_json,
                    const char* header_version, McpBuf* resp_out,
                    int* http_status_out) {
  int status = http_ok;
  const char* id_raw = NULL;
  size_t id_len = 0;
  bool has_id = mcp_json_find_raw(req_json, "id", &id_raw, &id_len);

  McpBuf jsonrpc;
  McpBuf method;
  McpBuf params_copy;
  McpBuf meta_ver;
  mcp_buf_init(&jsonrpc);
  mcp_buf_init(&method);
  mcp_buf_init(&params_copy);
  mcp_buf_init(&meta_ver);

  if (has_id && !is_valid_json_id(id_raw, id_len)) {
    write_rpc_error(resp_out, NULL, 0U, err_invalid_request,
                    "invalid JSON-RPC id", NULL);
    status = http_bad_request;
    goto done;
  }

  if (!mcp_json_get_string(req_json, "jsonrpc", &jsonrpc) ||
      strcmp(jsonrpc.data, "2.0") != 0 ||
      !mcp_json_get_string(req_json, "method", &method) || method.len == 0) {
    write_rpc_error(resp_out, id_raw, id_len, err_invalid_request,
                    "invalid JSON-RPC 2.0 request", NULL);
    status = http_bad_request;
    goto done;
  }

  const char* params_raw = NULL;
  size_t params_len = 0;
  if (mcp_json_find_raw(req_json, "params", &params_raw, &params_len) &&
      params_len > 0) {
    mcp_buf_append_bytes(&params_copy, params_raw, params_len);
  } else {
    mcp_buf_append_str(&params_copy, "{}");
  }
  if (params_copy.oom) {
    write_rpc_error(resp_out, id_raw, id_len, err_internal,
                    "out of memory processing request", NULL);
    goto done;
  }

  /* Notifications (e.g. notifications/initialized) have no id and expect 202.
   */
  static const char notif_prefix[] = "notifications/";
  if (strncmp(method.data, notif_prefix, sizeof(notif_prefix) - 1U) == 0 &&
      id_len == 0) {
    mcp_buf_clear(resp_out);
    status = http_accepted;
    goto done;
  }

  bool has_hdr = (header_version != NULL && header_version[0] != '\0');
  bool has_meta =
      extract_meta_version(params_copy.data, &meta_ver) && meta_ver.len > 0;

  if (has_hdr && !is_supported_protocol_version(header_version)) {
    write_unsupported_version(resp_out, id_raw, id_len, header_version);
    status = http_bad_request;
    goto done;
  }
  if (has_meta && !is_supported_protocol_version(meta_ver.data)) {
    write_unsupported_version(resp_out, id_raw, id_len, meta_ver.data);
    status = http_bad_request;
    goto done;
  }

  if (strcmp(method.data, "initialize") == 0) {
    McpBuf init_res;
    mcp_buf_init(&init_res);
    mcp_buf_append_str(&init_res,
                       "{\"protocolVersion\":\"" MCP_PROTOCOL_VERSION "\"");
    mcp_buf_append_str(
        &init_res,
        ",\"capabilities\":{\"tools\":{}},"
        "\"serverInfo\":{\"name\":\"" MCP_SERVER_NAME
        "\",\"version\":\"" MCP_SERVER_VERSION
        "\"},\"instructions\":\"Control a live Apple II running in LinApple. "
        "Screen observations adapt to the active Apple II video mode: text "
        "modes return 24 text_lines only; mixed modes return bottom 4 "
        "text_lines plus a cropped PNG of the top graphics region; full "
        "graphics modes return a full PNG. Execution runs live in real time "
        "unless paused via set_execution.\"}");
    if (init_res.oom) {
      write_rpc_error(resp_out, id_raw, id_len, err_internal,
                      "out of memory building initialize response", NULL);
    } else {
      write_rpc_result(resp_out, id_raw, id_len, init_res.data);
    }
    mcp_buf_free(&init_res);
  } else if (strcmp(method.data, "ping") == 0) {
    write_rpc_result(resp_out, id_raw, id_len, "{}");
  } else if (strcmp(method.data, "server/discover") == 0) {
    const char* discover =
        "{\"protocolVersion\":\"" MCP_PROTOCOL_VERSION
        "\",\"supportedProtocolVersions\":[\"" MCP_PROTOCOL_VERSION
        "\"],\"serverInfo\":{\"name\":"
        "\"" MCP_SERVER_NAME "\",\"version\":\"" MCP_SERVER_VERSION
        "\"},\"capabilities\":{\"tools\":{}},"
        "\"instructions\":\"Control a live Apple II running in LinApple. "
        "Screen observations adapt to the active Apple II video mode: text "
        "modes return 24 text_lines only; mixed modes return bottom 4 "
        "text_lines plus a cropped PNG of the top graphics region; full "
        "graphics modes return a full PNG. Execution runs live in real time "
        "unless paused via set_execution.\","
        "\"_meta\":{\"io.modelcontextprotocol/"
        "serverInfo\":{\"name\":\"" MCP_SERVER_NAME
        "\",\"version\":\"" MCP_SERVER_VERSION "\"}}}";
    write_rpc_result(resp_out, id_raw, id_len, discover);
  } else if (strcmp(method.data, "tools/list") == 0) {
    McpBuf tools_json;
    mcp_buf_init(&tools_json);
    append_tools_list_json(&tools_json);
    if (tools_json.oom) {
      write_rpc_error(resp_out, id_raw, id_len, err_internal,
                      "out of memory building tools list", NULL);
    } else {
      write_rpc_result(resp_out, id_raw, id_len, tools_json.data);
    }
    mcp_buf_free(&tools_json);
  } else if (strcmp(method.data, "tools/call") == 0) {
    McpBuf tool_name;
    mcp_buf_init(&tool_name);
    if (!mcp_json_get_string(params_copy.data, "name", &tool_name) ||
        tool_name.len == 0) {
      write_rpc_error(resp_out, id_raw, id_len, err_invalid_params,
                      "tools/call requires name", NULL);
      status = http_bad_request;
    } else {
      const char* args_raw = NULL;
      size_t args_len = 0;
      McpBuf args_copy;
      McpBuf tool_res;
      mcp_buf_init(&args_copy);
      mcp_buf_init(&tool_res);
      if (mcp_json_find_raw(params_copy.data, "arguments", &args_raw,
                            &args_len) &&
          args_len > 0) {
        mcp_buf_append_bytes(&args_copy, args_raw, args_len);
      } else {
        mcp_buf_append_str(&args_copy, "{}");
      }
      if (args_copy.oom) {
        write_rpc_error(resp_out, id_raw, id_len, err_internal,
                        "out of memory copying tool arguments", NULL);
      } else {
        dispatch_tool(srv, tool_name.data, args_copy.data, &tool_res);
        if (tool_res.oom || tool_res.data == NULL) {
          write_rpc_error(resp_out, id_raw, id_len, err_internal,
                          "out of memory building tool response", NULL);
        } else {
          write_rpc_result(resp_out, id_raw, id_len, tool_res.data);
        }
      }
      mcp_buf_free(&args_copy);
      mcp_buf_free(&tool_res);
    }
    mcp_buf_free(&tool_name);
  } else {
    McpBuf msg;
    mcp_buf_init(&msg);
    mcp_buf_append_str(&msg, "method not found: ");
    mcp_buf_append_str(&msg, method.data);
    write_rpc_error(resp_out, id_raw, id_len, err_method_not_found, msg.data,
                    NULL);
    mcp_buf_free(&msg);
  }

done:
  if (http_status_out != NULL) {
    *http_status_out = status;
  }
  mcp_buf_free(&jsonrpc);
  mcp_buf_free(&method);
  mcp_buf_free(&params_copy);
  mcp_buf_free(&meta_ver);
}

static bool send_all_fd(int fd, const char* data, size_t len) {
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

static bool strncase_eq(const char* a, const char* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
      return false;
    }
  }
  return true;
}

static const char* find_bytes(const char* hay, size_t hay_len,
                              const char* needle, size_t needle_len) {
  if (needle_len == 0 || hay_len < needle_len) {
    return NULL;
  }
  const size_t limit = hay_len - needle_len;
  for (size_t i = 0; i <= limit; ++i) {
    if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0) {
      return hay + i;
    }
  }
  return NULL;
}

static void copy_trimmed_header(const char* start, const char* end, char* dst,
                                size_t dst_size) {
  while (start < end && (*start == ' ' || *start == '\t')) {
    ++start;
  }
  while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
    --end;
  }
  size_t len = (size_t)(end - start);
  if (len >= dst_size) {
    len = dst_size - 1U;
  }
  memcpy(dst, start, len);
  dst[len] = '\0';
}

/* Returns 0 on success, 1 on malformed, 2 on > max_http_body_bytes. */
static int parse_content_length(const char* start, const char* end,
                                size_t* out) {
  while (start < end && (*start == ' ' || *start == '\t')) {
    ++start;
  }
  while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
    --end;
  }
  if (start >= end) {
    return 1;
  }
  size_t val = 0;
  for (const char* p = start; p < end; ++p) {
    if (!isdigit((unsigned char)*p)) {
      return 1;
    }
    size_t d = (size_t)(*p - '0');
    if (val > ((size_t)max_http_body_bytes - d) / (size_t)decimal_base) {
      return 2;
    }
    val = (val * (size_t)decimal_base) + d;
  }
  *out = val;
  return 0;
}

static bool is_allowed_origin(const char* origin) {
  if (origin == NULL || origin[0] == '\0') {
    return true;
  }
  static const char* const prefixes[] = {
      "http://localhost",  "https://localhost", "http://127.0.0.1",
      "https://127.0.0.1", "http://[::1]",      "https://[::1]",
  };
  for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
    size_t plen = strlen(prefixes[i]);
    if (!strncase_eq(origin, prefixes[i], plen)) {
      continue;
    }
    char next = origin[plen];
    if (next == '\0') {
      return true;
    }
    if (next != ':') {
      continue;
    }
    const char* p = origin + plen + 1;
    if (*p == '\0') {
      return false;
    }
    while (*p != '\0') {
      if (!isdigit((unsigned char)*p)) {
        return false;
      }
      ++p;
    }
    return true;
  }
  return false;
}

static void send_simple_http(int fd, const char* resp) {
  send_all_fd(fd, resp, strlen(resp));
}

/* Scans Content-Length / Transfer-Encoding headers; returns 0 or HTTP error. */
static int parse_http_framing_headers(const char* raw, const char* sep,
                                      size_t* content_length_out) {
  static const char hdr_content_length[] = "Content-Length:";
  static const char hdr_transfer_encoding[] = "Transfer-Encoding:";
  const size_t cl_len = sizeof(hdr_content_length) - 1U;
  const size_t te_len = sizeof(hdr_transfer_encoding) - 1U;

  bool have_cl = false;
  size_t cl_val = 0;
  const char* p = raw;

  while (p < sep) {
    const char* line_end = find_bytes(p, (size_t)(sep - p) + 2U, "\r\n", 2U);
    if (line_end == NULL || line_end > sep) {
      break;
    }
    size_t llen = (size_t)(line_end - p);
    if (llen >= te_len && strncase_eq(p, hdr_transfer_encoding, te_len)) {
      return http_not_implemented;
    }
    if (llen >= cl_len && strncase_eq(p, hdr_content_length, cl_len)) {
      size_t parsed = 0;
      int rc = parse_content_length(p + cl_len, line_end, &parsed);
      if (rc == 2) {
        return http_payload_too_large;
      }
      if (rc != 0 || (have_cl && parsed != cl_val)) {
        return http_bad_request;
      }
      have_cl = true;
      cl_val = parsed;
    }
    p = line_end + 2;
  }

  *content_length_out = cl_val;
  return 0;
}

/* Reads one HTTP request; returns 0 on success, -1 on EOF, or HTTP status. */
static int read_http_request(int fd, McpBuf* raw, size_t* header_end_out,
                             size_t* content_length_out) {
  char buf[4096];
  size_t header_end = 0;
  size_t content_length = 0;
  bool have_headers = false;

  while (raw->len < (size_t)max_http_body_bytes + 65536U) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0 || !mcp_buf_append_bytes(raw, buf, (size_t)n)) {
      break;
    }
    if (!have_headers) {
      const char* sep = find_bytes(raw->data, raw->len, "\r\n\r\n", 4U);
      if (sep == NULL) {
        continue;
      }
      have_headers = true;
      header_end = (size_t)(sep - raw->data) + 4U;
      int framing_err =
          parse_http_framing_headers(raw->data, sep, &content_length);
      if (framing_err != 0) {
        return framing_err;
      }
    }
    if (raw->len - header_end >= content_length) {
      break;
    }
  }

  if (!have_headers) {
    return -1;
  }
  if (raw->len - header_end < content_length) {
    return http_bad_request;
  }
  *header_end_out = header_end;
  *content_length_out = content_length;
  return 0;
}

typedef struct HttpHeaders {
  char protocol_version[64];
  char accept[128];
  char origin[256];
} HttpHeaders;

static void parse_http_request_headers(const char* raw, size_t header_end,
                                       HttpHeaders* out) {
  static const char hdr_protocol_version[] = "MCP-Protocol-Version:";
  static const char hdr_accept[] = "Accept:";
  static const char hdr_origin[] = "Origin:";
  const size_t pv_len = sizeof(hdr_protocol_version) - 1U;
  const size_t ac_len = sizeof(hdr_accept) - 1U;
  const size_t or_len = sizeof(hdr_origin) - 1U;

  memset(out, 0, sizeof(*out));
  const char* p = find_bytes(raw, header_end, "\r\n", 2U);
  if (p == NULL) {
    return;
  }
  p += 2;
  const char* end = raw + header_end - 4U;
  while (p < end) {
    const char* line_end = find_bytes(p, (size_t)(end - p) + 2U, "\r\n", 2U);
    if (line_end == NULL || line_end > end) {
      break;
    }
    size_t llen = (size_t)(line_end - p);
    if (llen > pv_len && strncase_eq(p, hdr_protocol_version, pv_len)) {
      copy_trimmed_header(p + pv_len, line_end, out->protocol_version,
                          sizeof(out->protocol_version));
    } else if (llen > ac_len && strncase_eq(p, hdr_accept, ac_len)) {
      copy_trimmed_header(p + ac_len, line_end, out->accept,
                          sizeof(out->accept));
    } else if (llen > or_len && strncase_eq(p, hdr_origin, or_len)) {
      copy_trimmed_header(p + or_len, line_end, out->origin,
                          sizeof(out->origin));
    }
    p = line_end + 2;
  }
}

static void handle_http_conn(const McpServer* srv, int fd) {
  struct timeval tv;
  tv.tv_sec = http_timeout_secs;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  McpBuf raw;
  mcp_buf_init(&raw);
  size_t header_end = 0;
  size_t content_length = 0;
  int read_rc = read_http_request(fd, &raw, &header_end, &content_length);

  if (read_rc == http_payload_too_large) {
    send_simple_http(fd,
                     "HTTP/1.1 413 Payload Too Large\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&raw);
    return;
  }
  if (read_rc == http_not_implemented) {
    send_simple_http(fd,
                     "HTTP/1.1 501 Not Implemented\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&raw);
    return;
  }
  if (read_rc == http_bad_request) {
    send_simple_http(fd,
                     "HTTP/1.1 400 Bad Request\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&raw);
    return;
  }
  if (read_rc != 0) {
    mcp_buf_free(&raw);
    return;
  }

  /* Parse request line. */
  char method[16] = {0};
  char path[256] = {0};
  if (sscanf(raw.data, "%15s %255s", method, path) != 2) {
    send_simple_http(fd,
                     "HTTP/1.1 400 Bad Request\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&raw);
    return;
  }

  HttpHeaders hdrs;
  parse_http_request_headers(raw.data, header_end, &hdrs);
  if (!is_allowed_origin(hdrs.origin)) {
    send_simple_http(fd,
                     "HTTP/1.1 403 Forbidden\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&raw);
    return;
  }

  McpBuf http_out;
  mcp_buf_init(&http_out);

  if (strcmp(method, "GET") == 0 && strcmp(path, "/health") == 0) {
    McpBuf body;
    mcp_buf_init(&body);
    mcp_buf_append_str(
        &body, "{\"ok\":true,\"protocolVersion\":\"" MCP_PROTOCOL_VERSION
               "\",\"socket\":");
    mcp_buf_append_json_cstr(&body, srv->socket_path);
    mcp_buf_append_str(&body, "}\n");
    mcp_buf_append_str(&http_out,
                       "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                       "MCP-Protocol-Version: " MCP_PROTOCOL_VERSION
                       "\r\nContent-Length: ");
    mcp_buf_append_int(&http_out, (long long)body.len);
    mcp_buf_append_str(&http_out, "\r\nConnection: close\r\n\r\n");
    mcp_buf_append_bytes(&http_out, body.data, body.len);
    send_all_fd(fd, http_out.data, http_out.len);
    mcp_buf_free(&body);
    mcp_buf_free(&http_out);
    mcp_buf_free(&raw);
    return;
  }

  if (strcmp(path, "/mcp") != 0) {
    send_simple_http(fd,
                     "HTTP/1.1 404 Not Found\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&http_out);
    mcp_buf_free(&raw);
    return;
  }

  if (strcmp(method, "DELETE") == 0) {
    send_simple_http(
        fd,
        "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&http_out);
    mcp_buf_free(&raw);
    return;
  }

  if (strcmp(method, "POST") != 0) {
    send_simple_http(
        fd,
        "HTTP/1.1 405 Method Not Allowed\r\nAllow: POST, "
        "DELETE\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&http_out);
    mcp_buf_free(&raw);
    return;
  }

  McpBuf body;
  mcp_buf_init(&body);
  if (raw.len > header_end) {
    size_t blen = raw.len - header_end;
    if (content_length > 0 && blen > content_length) {
      blen = content_length;
    }
    mcp_buf_append_bytes(&body, raw.data + header_end, blen);
  }

  McpBuf rpc_resp;
  mcp_buf_init(&rpc_resp);
  int status = http_ok;
  mcp_handle_rpc(srv, body.data != NULL ? body.data : "", hdrs.protocol_version,
                 &rpc_resp, &status);

  if (status == http_accepted) {
    send_simple_http(fd,
                     "HTTP/1.1 202 Accepted\r\nContent-Length: "
                     "0\r\nConnection: close\r\n\r\n");
    mcp_buf_free(&rpc_resp);
    mcp_buf_free(&body);
    mcp_buf_free(&http_out);
    mcp_buf_free(&raw);
    return;
  }

  bool wants_sse = (strstr(hdrs.accept, "text/event-stream") != NULL &&
                    strstr(hdrs.accept, "application/json") == NULL);

  if (wants_sse && status == http_ok) {
    McpBuf sse;
    mcp_buf_init(&sse);
    mcp_buf_append_str(&sse, "event: message\ndata: ");
    mcp_buf_append_bytes(&sse, rpc_resp.data, rpc_resp.len);
    mcp_buf_append_str(&sse, "\n\n");

    mcp_buf_append_str(
        &http_out,
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
        "Cache-Control: no-cache\r\nMCP-Protocol-Version: " MCP_PROTOCOL_VERSION
        "\r\nContent-Length: ");
    mcp_buf_append_int(&http_out, (long long)sse.len);
    mcp_buf_append_str(&http_out, "\r\nConnection: close\r\n\r\n");
    mcp_buf_append_bytes(&http_out, sse.data, sse.len);
    send_all_fd(fd, http_out.data, http_out.len);
    mcp_buf_free(&sse);
  } else {
    const char* status_text =
        (status == http_ok) ? "200 OK" : "400 Bad Request";
    mcp_buf_append_str(&http_out, "HTTP/1.1 ");
    mcp_buf_append_str(&http_out, status_text);
    mcp_buf_append_str(&http_out,
                       "\r\nContent-Type: application/json\r\n"
                       "MCP-Protocol-Version: " MCP_PROTOCOL_VERSION
                       "\r\nContent-Length: ");
    mcp_buf_append_int(&http_out, (long long)rpc_resp.len);
    mcp_buf_append_str(&http_out, "\r\nConnection: close\r\n\r\n");
    mcp_buf_append_bytes(&http_out, rpc_resp.data, rpc_resp.len);
    send_all_fd(fd, http_out.data, http_out.len);
  }

  mcp_buf_free(&rpc_resp);
  mcp_buf_free(&body);
  mcp_buf_free(&http_out);
  mcp_buf_free(&raw);
}

int mcp_serve_http(const McpServer* srv, const char* bind_host, int port) {
  int lfd = socket(AF_INET, SOCK_STREAM, 0);
  if (lfd < 0) {
    fprintf(stderr, "linapple-mcp: socket() failed: %s\n", strerror(errno));
    return 1;
  }
  int yes = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons((uint16_t)port);
  if (inet_pton(AF_INET, bind_host, &addr.sin_addr) != 1) {
    fprintf(stderr, "linapple-mcp: invalid listen host '%s'\n", bind_host);
    close(lfd);
    return 1;
  }

  if (bind(lfd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
    fprintf(stderr, "linapple-mcp: bind(%s:%d) failed: %s\n", bind_host, port,
            strerror(errno));
    close(lfd);
    return 1;
  }
  if (listen(lfd, 16) != 0) {
    fprintf(stderr, "linapple-mcp: listen() failed: %s\n", strerror(errno));
    close(lfd);
    return 1;
  }

  fprintf(stderr,
          "linapple-mcp (%s) listening on http://%s:%d/mcp (socket=%s, "
          "states=%s)\n",
          MCP_PROTOCOL_VERSION, bind_host, port, srv->socket_path,
          srv->states.dir);

  for (;;) {
    int cfd = accept(lfd, NULL, NULL);
    if (cfd < 0) {
      if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN ||
          errno == EWOULDBLOCK || errno == EMFILE || errno == ENFILE) {
        continue;
      }
      break;
    }
    handle_http_conn(srv, cfd);
    close(cfd);
  }

  close(lfd);
  return 0;
}

static void write_stdio_response(FILE* out, const McpBuf* resp) {
  if (resp->len == 0 || resp->data == NULL) {
    return;
  }
  fwrite(resp->data, 1U, resp->len, out);
  fputc('\n', out);
  fflush(out);
}

static void handle_stdio_line(const McpServer* srv, McpBuf* line, McpBuf* resp,
                              bool* oversized, FILE* out) {
  if (*oversized) {
    write_rpc_error(resp, NULL, 0U, err_invalid_request,
                    "request exceeds maximum line size", NULL);
    write_stdio_response(out, resp);
    *oversized = false;
    return;
  }
  if (line->len > 0 && line->data[line->len - 1U] == '\r') {
    --line->len;
    line->data[line->len] = '\0';
  }
  if (line->len == 0 || line->oom || line->data == NULL) {
    return;
  }
  int status = http_ok;
  mcp_handle_rpc(srv, line->data, NULL, resp, &status);
  if (status != http_accepted) {
    write_stdio_response(out, resp);
  }
}

int mcp_serve_stdio(const McpServer* srv, FILE* in, FILE* out) {
  McpBuf line;
  McpBuf resp;
  mcp_buf_init(&line);
  mcp_buf_init(&resp);

  bool oversized = false;
  int ch = 0;
  while ((ch = fgetc(in)) != EOF) {
    if (ch == '\n') {
      handle_stdio_line(srv, &line, &resp, &oversized, out);
      mcp_buf_clear(&line);
      continue;
    }
    if (oversized) {
      continue;
    }
    if (line.len >= (size_t)max_stdio_line_bytes) {
      oversized = true;
      continue;
    }
    mcp_buf_append_char(&line, (char)ch);
  }

  mcp_buf_free(&line);
  mcp_buf_free(&resp);
  return 0;
}
