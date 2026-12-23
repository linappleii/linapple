/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_buf.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  b64_in_group = 3U,
  b64_out_group = 4U,
  b64_shift_0 = 18U,
  b64_shift_1 = 12U,
  b64_shift_2 = 6U,
  b64_mask = 0x3FU,
  b64_bits_per_char = 6,
  b64_lower_offset = 26,
  b64_digit_offset = 52,
  b64_plus_val = 62,
  b64_slash_val = 63,
  byte_mask = 0xFFU,
  hex_alpha_offset = 10,
  utf8_2byte_prefix = 0xC0U,
  utf8_3byte_prefix = 0xE0U,
  utf8_cont_mask = 0x3FU,
  utf8_shift_6 = 6U,
  utf8_shift_12 = 12U,
  false_literal_len = 5U,
  decimal_base = 10,
};

void mcp_buf_init(McpBuf* b) {
  b->data = NULL;
  b->len = 0;
  b->cap = 0;
  b->oom = false;
}

void mcp_buf_free(McpBuf* b) {
  free(b->data);
  b->data = NULL;
  b->len = 0;
  b->cap = 0;
  b->oom = false;
}

void mcp_buf_clear(McpBuf* b) {
  b->len = 0;
  if (b->data != NULL) {
    b->data[0] = '\0';
    b->oom = false;
  }
}

bool mcp_buf_reserve(McpBuf* b, size_t extra) {
  if (b->oom) {
    return false;
  }
  if (extra > (SIZE_MAX - b->len - 1U)) {
    b->oom = true;
    return false;
  }
  size_t needed = b->len + extra + 1U;
  if (needed <= b->cap) {
    return true;
  }
  size_t new_cap = b->cap == 0 ? 256U : b->cap;
  while (new_cap < needed) {
    if (new_cap > SIZE_MAX / 2U) {
      new_cap = needed;
      break;
    }
    new_cap *= 2U;
  }
  char* next = (char*)realloc(b->data, new_cap);
  if (next == NULL) {
    b->oom = true;
    return false;
  }
  b->data = next;
  b->cap = new_cap;
  return true;
}

bool mcp_buf_append_bytes(McpBuf* b, const void* src, size_t n) {
  if (n == 0) {
    if (b->data == NULL) {
      if (!mcp_buf_reserve(b, 0)) {
        return false;
      }
      b->data[0] = '\0';
      return true;
    }
    return !b->oom;
  }
  if (!mcp_buf_reserve(b, n)) {
    return false;
  }
  memcpy(b->data + b->len, src, n);
  b->len += n;
  b->data[b->len] = '\0';
  return true;
}

bool mcp_buf_append_str(McpBuf* b, const char* s) {
  if (s == NULL) {
    return true;
  }
  return mcp_buf_append_bytes(b, s, strlen(s));
}

bool mcp_buf_append_char(McpBuf* b, char c) {
  return mcp_buf_append_bytes(b, &c, 1U);
}

bool mcp_buf_append_int(McpBuf* b, long long v) {
  char tmp[32];
  int n = snprintf(tmp, sizeof(tmp), "%lld", v);
  if (n < 0) {
    return false;
  }
  return mcp_buf_append_bytes(b, tmp, (size_t)n);
}

bool mcp_buf_append_json_str(McpBuf* b, const char* s, size_t len) {
  if (!mcp_buf_append_char(b, '"')) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)s[i];
    switch (ch) {
      case '"':
        if (!mcp_buf_append_str(b, "\\\"")) {
          return false;
        }
        break;
      case '\\':
        if (!mcp_buf_append_str(b, "\\\\")) {
          return false;
        }
        break;
      case '\b':
        if (!mcp_buf_append_str(b, "\\b")) {
          return false;
        }
        break;
      case '\f':
        if (!mcp_buf_append_str(b, "\\f")) {
          return false;
        }
        break;
      case '\n':
        if (!mcp_buf_append_str(b, "\\n")) {
          return false;
        }
        break;
      case '\r':
        if (!mcp_buf_append_str(b, "\\r")) {
          return false;
        }
        break;
      case '\t':
        if (!mcp_buf_append_str(b, "\\t")) {
          return false;
        }
        break;
      default:
        if (ch < 0x20U) {
          char esc[8];
          snprintf(esc, sizeof(esc), "\\u%04x", ch);
          if (!mcp_buf_append_str(b, esc)) {
            return false;
          }
        } else {
          if (!mcp_buf_append_char(b, (char)ch)) {
            return false;
          }
        }
        break;
    }
  }
  return mcp_buf_append_char(b, '"');
}

bool mcp_buf_append_json_cstr(McpBuf* b, const char* s) {
  if (s == NULL) {
    return mcp_buf_append_str(b, "\"\"");
  }
  return mcp_buf_append_json_str(b, s, strlen(s));
}

bool mcp_base64_encode(const uint8_t* src, size_t len, McpBuf* out) {
  static const char table[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (len > ((SIZE_MAX / b64_out_group) * b64_in_group) - 2U) {
    out->oom = true;
    return false;
  }
  size_t out_len = ((len + 2U) / b64_in_group) * b64_out_group;
  if (!mcp_buf_reserve(out, out_len)) {
    return false;
  }
  size_t i = 0;
  while (i + b64_in_group <= len) {
    uint32_t t = ((uint32_t)src[i] << 16U) | ((uint32_t)src[i + 1U] << 8U) |
                 (uint32_t)src[i + 2U];
    char quad[4] = {
        table[(t >> b64_shift_0) & b64_mask],
        table[(t >> b64_shift_1) & b64_mask],
        table[(t >> b64_shift_2) & b64_mask],
        table[t & b64_mask],
    };
    mcp_buf_append_bytes(out, quad, b64_out_group);
    i += b64_in_group;
  }
  size_t rem = len - i;
  if (rem == 1U) {
    uint32_t t = (uint32_t)src[i] << 16U;
    char quad[4] = {
        table[(t >> b64_shift_0) & b64_mask],
        table[(t >> b64_shift_1) & b64_mask],
        '=',
        '=',
    };
    mcp_buf_append_bytes(out, quad, b64_out_group);
  } else if (rem == 2U) {
    uint32_t t = ((uint32_t)src[i] << 16U) | ((uint32_t)src[i + 1U] << 8U);
    char quad[4] = {
        table[(t >> b64_shift_0) & b64_mask],
        table[(t >> b64_shift_1) & b64_mask],
        table[(t >> b64_shift_2) & b64_mask],
        '=',
    };
    mcp_buf_append_bytes(out, quad, b64_out_group);
  }
  return !out->oom;
}

static int b64_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + b64_lower_offset;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + b64_digit_offset;
  }
  if (c == '+') {
    return b64_plus_val;
  }
  if (c == '/') {
    return b64_slash_val;
  }
  return -1;
}

bool mcp_base64_decode(const char* src, size_t len, uint8_t** out_data,
                       size_t* out_len) {
  if (src == NULL || out_data == NULL || out_len == NULL ||
      len > SIZE_MAX - b64_in_group) {
    return false;
  }
  size_t max_out = (((len + b64_in_group) / b64_out_group) * b64_in_group) + 1U;
  uint8_t* buf = (uint8_t*)malloc(max_out);
  if (buf == NULL) {
    return false;
  }
  size_t written = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)src[i];
    if (ch == '=') {
      break;
    }
    if (isspace(ch)) {
      continue;
    }
    int v = b64_val(ch);
    if (v < 0) {
      free(buf);
      return false;
    }
    acc = (acc << (unsigned)b64_bits_per_char) | (uint32_t)v;
    bits += b64_bits_per_char;
    if (bits >= 8) {
      bits -= 8;
      buf[written++] = (uint8_t)((acc >> (unsigned)bits) & byte_mask);
    }
  }
  *out_data = buf;
  *out_len = written;
  return true;
}

static const char* skip_ws(const char* p) {
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
    ++p;
  }
  return p;
}

static const char* decode_json_unicode_escape(const char* p, McpBuf* out) {
  unsigned int code = 0;
  for (int k = 0; k < 4; ++k) {
    char h = *p++;
    if (h == '\0') {
      return NULL;
    }
    code <<= 4U;
    if (h >= '0' && h <= '9') {
      code |= (unsigned int)(h - '0');
    } else if (h >= 'a' && h <= 'f') {
      code |= (unsigned int)(h - 'a' + hex_alpha_offset);
    } else if (h >= 'A' && h <= 'F') {
      code |= (unsigned int)(h - 'A' + hex_alpha_offset);
    } else {
      return NULL;
    }
  }
  if (code == 0U) {
    return NULL;
  }
  if (out == NULL) {
    return p;
  }
  if (code < 0x80U) {
    mcp_buf_append_char(out, (char)code);
    return p;
  }
  if (code < 0x800U) {
    mcp_buf_append_char(out,
                        (char)(utf8_2byte_prefix | (code >> utf8_shift_6)));
    mcp_buf_append_char(out, (char)(0x80U | (code & utf8_cont_mask)));
    return p;
  }
  mcp_buf_append_char(out, (char)(utf8_3byte_prefix | (code >> utf8_shift_12)));
  mcp_buf_append_char(
      out, (char)(0x80U | ((code >> utf8_shift_6) & utf8_cont_mask)));
  mcp_buf_append_char(out, (char)(0x80U | (code & utf8_cont_mask)));
  return p;
}

static const char* parse_string_impl(const char* p, McpBuf* out) {
  if (*p != '"') {
    return NULL;
  }
  ++p;
  if (out != NULL) {
    mcp_buf_clear(out);
    if (!mcp_buf_reserve(out, 16U)) {
      return NULL;
    }
    out->data[0] = '\0';
  }
  while (*p != '\0') {
    char ch = *p++;
    if (ch == '"') {
      return (out != NULL && out->oom) ? NULL : p;
    }
    if (ch != '\\') {
      if (out != NULL) {
        mcp_buf_append_char(out, ch);
      }
      continue;
    }
    if (*p == '\0') {
      return NULL;
    }
    char esc = *p++;
    if (esc == 'u') {
      p = decode_json_unicode_escape(p, out);
      if (p == NULL) {
        return NULL;
      }
      continue;
    }
    char decoded = 0;
    switch (esc) {
      case '"':
        decoded = '"';
        break;
      case '\\':
        decoded = '\\';
        break;
      case '/':
        decoded = '/';
        break;
      case 'b':
        decoded = '\b';
        break;
      case 'f':
        decoded = '\f';
        break;
      case 'n':
        decoded = '\n';
        break;
      case 'r':
        decoded = '\r';
        break;
      case 't':
        decoded = '\t';
        break;
      default:
        return NULL;
    }
    if (out != NULL) {
      mcp_buf_append_char(out, decoded);
    }
  }
  return NULL;
}

static const char* skip_value(const char* p) {
  p = skip_ws(p);
  if (*p == '\0') {
    return NULL;
  }
  if (*p == '"') {
    return parse_string_impl(p, NULL);
  }
  if (*p == '{' || *p == '[') {
    char open = *p;
    char close = (open == '{') ? '}' : ']';
    int depth = 0;
    while (*p != '\0') {
      if (*p == '"') {
        p = parse_string_impl(p, NULL);
        if (p == NULL) {
          return NULL;
        }
        continue;
      }
      if (*p == open) {
        ++depth;
      } else if (*p == close) {
        --depth;
        if (depth == 0) {
          return p + 1;
        }
      }
      ++p;
    }
    return NULL;
  }
  const char* start = p;
  while (*p != '\0' && *p != ',' && *p != '}' && *p != ']' && *p != ' ' &&
         *p != '\t' && *p != '\r' && *p != '\n') {
    ++p;
  }
  return (p > start) ? p : NULL;
}

bool mcp_json_find_raw(const char* obj, const char* key, const char** out_start,
                       size_t* out_len) {
  if (obj == NULL || key == NULL) {
    return false;
  }
  const char* p = skip_ws(obj);
  if (*p != '{') {
    return false;
  }
  ++p;
  const size_t key_len = strlen(key);
  McpBuf name;
  mcp_buf_init(&name);
  bool found = false;

  while (*p != '\0') {
    p = skip_ws(p);
    if (*p == '}') {
      break;
    }
    p = parse_string_impl(p, &name);
    if (p == NULL) {
      break;
    }
    p = skip_ws(p);
    if (*p != ':') {
      break;
    }
    p = skip_ws(p + 1);
    const char* val_start = p;
    const char* val_end = skip_value(p);
    if (val_end == NULL) {
      break;
    }
    if (name.data != NULL && name.len == key_len &&
        memcmp(name.data, key, key_len) == 0) {
      if (out_start != NULL) {
        *out_start = val_start;
      }
      if (out_len != NULL) {
        *out_len = (size_t)(val_end - val_start);
      }
      found = true;
      break;
    }
    p = skip_ws(val_end);
    if (*p == ',') {
      ++p;
    } else {
      break;
    }
  }

  mcp_buf_free(&name);
  return found;
}

bool mcp_json_get_string(const char* obj, const char* key, McpBuf* out) {
  const char* start = NULL;
  size_t len = 0;
  if (!mcp_json_find_raw(obj, key, &start, &len) || len == 0 || *start != '"') {
    return false;
  }
  return parse_string_impl(start, out) != NULL;
}

bool mcp_json_get_bool(const char* obj, const char* key, bool* out) {
  const char* start = NULL;
  size_t len = 0;
  if (!mcp_json_find_raw(obj, key, &start, &len)) {
    return false;
  }
  if (len == 4U && strncmp(start, "true", 4U) == 0) {
    *out = true;
    return true;
  }
  if (len == false_literal_len &&
      strncmp(start, "false", false_literal_len) == 0) {
    *out = false;
    return true;
  }
  return false;
}

bool mcp_json_get_int(const char* obj, const char* key, int* out) {
  const char* start = NULL;
  size_t len = 0;
  if (!mcp_json_find_raw(obj, key, &start, &len) || len == 0) {
    return false;
  }
  if (*start != '-' && !isdigit((unsigned char)*start)) {
    return false;
  }
  errno = 0;
  char* end = NULL;
  long v = strtol(start, &end, decimal_base);
  if (errno == ERANGE || end != start + len || v < INT_MIN || v > INT_MAX) {
    return false;
  }
  *out = (int)v;
  return true;
}

bool mcp_json_parse_string_array_to_json(const char* obj, const char* key,
                                         McpBuf* out_json) {
  const char* start = NULL;
  size_t len = 0;
  if (!mcp_json_find_raw(obj, key, &start, &len) || len < 2U || *start != '[') {
    return false;
  }
  const char* end = start + len;
  const char* p = skip_ws(start + 1);

  mcp_buf_clear(out_json);
  if (!mcp_buf_append_char(out_json, '[')) {
    return false;
  }

  if (p < end && *p == ']') {
    return mcp_buf_append_char(out_json, ']') && !out_json->oom;
  }

  McpBuf elem;
  mcp_buf_init(&elem);
  bool first = true;
  bool ok = false;

  while (p < end) {
    p = parse_string_impl(p, &elem);
    if (p == NULL || p > end) {
      break;
    }
    if (!first) {
      mcp_buf_append_char(out_json, ',');
    }
    first = false;
    mcp_buf_append_json_str(out_json, elem.data != NULL ? elem.data : "",
                            elem.len);
    p = skip_ws(p);
    if (p >= end) {
      break;
    }
    if (*p == ',') {
      p = skip_ws(p + 1);
      continue;
    }
    ok = (*p == ']');
    break;
  }

  mcp_buf_free(&elem);
  if (!ok || !mcp_buf_append_char(out_json, ']') || out_json->oom) {
    mcp_buf_clear(out_json);
    return false;
  }
  return true;
}
