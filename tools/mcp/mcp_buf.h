/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct McpBuf {
  char* data;
  size_t len;
  size_t cap;
  bool oom;
} McpBuf;

void mcp_buf_init(McpBuf* b);
void mcp_buf_free(McpBuf* b);
void mcp_buf_clear(McpBuf* b);
bool mcp_buf_reserve(McpBuf* b, size_t extra);
bool mcp_buf_append_bytes(McpBuf* b, const void* src, size_t n);
bool mcp_buf_append_str(McpBuf* b, const char* s);
bool mcp_buf_append_char(McpBuf* b, char c);
bool mcp_buf_append_int(McpBuf* b, long long v);
bool mcp_buf_append_json_str(McpBuf* b, const char* s, size_t len);
bool mcp_buf_append_json_cstr(McpBuf* b, const char* s);

bool mcp_base64_encode(const uint8_t* src, size_t len, McpBuf* out);
bool mcp_base64_decode(const char* src, size_t len, uint8_t** out_data,
                       size_t* out_len);

/* Minimal JSON object field extractors (read-only over NUL-terminated JSON). */
bool mcp_json_find_raw(const char* obj, const char* key, const char** out_start,
                       size_t* out_len);
bool mcp_json_get_string(const char* obj, const char* key, McpBuf* out);
bool mcp_json_get_bool(const char* obj, const char* key, bool* out);
bool mcp_json_get_int(const char* obj, const char* key, int* out);
bool mcp_json_parse_string_array_to_json(const char* obj, const char* key,
                                         McpBuf* out_json);
