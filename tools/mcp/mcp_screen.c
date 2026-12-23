/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_screen.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_buf.h"
#include "mcp_png.h"

enum {
  apple_text_rows = 24,
  apple_text_cols = 80,
  ascii_mask = 0x7FU,
  ascii_del = 0x7FU,
  mousetext_lower_bound = 0x60U,
  flashing_mask = 0x3FU,
  utf8_max_copy = 7,
  hires_native_w = 280,
  dhires_native_w = 560,
  hires_full_h = 192,
  hires_mixed_h = 160,
  lores_native_w = 40,
  dlores_native_w = 80,
  lores_full_h = 48,
  lores_mixed_h = 40,
};

static const char* decode_mousetext_utf8(uint8_t idx) {
  static const char* const table[32] = {
      "\xEF\xA3\xBF", "\xEF\xA3\xBF", "\xE2\x86\x90", "\xE2\x86\x92",
      "\xE2\x86\x93", "\xE2\x86\x91", "\xE2\x96\x92", "\xE2\x96\x92",
      "\xE2\x86\x90", "\xE2\x86\x92", "\xE2\x86\x93", "\xE2\x86\x91",
      "\xE2\x94\x80", "\xE2\x8F\x8E", "\xE2\x96\x88", "\xE2\x94\x8C",
      "\xE2\x94\x90", "\xE2\x94\x94", "\xE2\x94\x98", "\xE2\x94\x80",
      "\xE2\x94\x80", "\xE2\x94\x9C", "\xE2\x94\xA4", "\xE2\x94\xAC",
      "\xE2\x94\xB4", "\xE2\x94\x82", "\xE2\x97\x86", "\xE2\x97\x87",
      "\xE2\x96\x92", "\xE2\x96\x92", "\xE2\x96\xBC", "\xE2\x96\xB2",
  };
  return (idx < 32U) ? table[idx] : "?";
}

static void decode_apple_cell(uint8_t b, bool alt_charset, char out_utf8[8],
                              const char** out_style) {
  if (b >= 0x80U) {
    uint8_t ch = b & ascii_mask;
    if (ch < 0x20U || ch == ascii_del) {
      ch = ' ';
    }
    out_utf8[0] = (char)ch;
    out_utf8[1] = '\0';
    *out_style = "normal";
    return;
  }
  if (b >= 0x40U) {
    if (alt_charset) {
      *out_style = "inverse";
      if (b >= mousetext_lower_bound) {
        out_utf8[0] = (char)b;
        out_utf8[1] = '\0';
      } else {
        const char* mt = decode_mousetext_utf8((uint8_t)(b - 0x40U));
        strncpy(out_utf8, mt, utf8_max_copy);
        out_utf8[utf8_max_copy] = '\0';
      }
      return;
    }
    uint8_t ch = b & flashing_mask;
    if (ch < 0x20U) {
      ch = (uint8_t)(ch + 0x40U);
    }
    out_utf8[0] = (char)ch;
    out_utf8[1] = '\0';
    *out_style = "flashing";
    return;
  }
  uint8_t ch = b;
  if (ch < 0x20U) {
    ch = (uint8_t)(ch + 0x40U);
  }
  out_utf8[0] = (char)ch;
  out_utf8[1] = '\0';
  *out_style = "inverse";
}

static bool has_non_space(const char* s) {
  if (s == NULL) {
    return false;
  }
  for (; *s != '\0'; ++s) {
    if (*s != ' ') {
      return true;
    }
  }
  return false;
}

static void native_graphics_info(bool is_hires, bool is_dhires, bool is_80col,
                                 bool is_mixed, const char** kind, int* nw,
                                 int* nh) {
  bool dhires = is_dhires && is_80col;
  if (is_hires) {
    *nh = is_mixed ? hires_mixed_h : hires_full_h;
    if (dhires) {
      *kind = "dhires";
      *nw = dhires_native_w;
    } else {
      *kind = "hires";
      *nw = hires_native_w;
    }
    return;
  }
  *nh = is_mixed ? lores_mixed_h : lores_full_h;
  if (dhires) {
    *kind = "dlores";
    *nw = dlores_native_w;
  } else {
    *kind = "lores";
    *nw = lores_native_w;
  }
}

static void append_highlight_span(McpBuf* highlights_json, bool* has_highlights,
                                  int row, int col, int len, const char* style,
                                  const McpBuf* span_buf) {
  if (!has_non_space(span_buf->data)) {
    return;
  }
  if (*has_highlights) {
    mcp_buf_append_char(highlights_json, ',');
  }
  *has_highlights = true;
  mcp_buf_append_str(highlights_json, "{\"row\":");
  mcp_buf_append_int(highlights_json, row);
  mcp_buf_append_str(highlights_json, ",\"col\":");
  mcp_buf_append_int(highlights_json, col);
  mcp_buf_append_str(highlights_json, ",\"len\":");
  mcp_buf_append_int(highlights_json, len);
  mcp_buf_append_str(highlights_json, ",\"style\":");
  mcp_buf_append_json_cstr(highlights_json, style);
  mcp_buf_append_str(highlights_json, ",\"text\":");
  mcp_buf_append_json_str(highlights_json, span_buf->data, span_buf->len);
  mcp_buf_append_char(highlights_json, '}');
}

static bool decode_text_rows(const uint8_t* cells, int cols, int start_row,
                             bool alt_charset, McpBuf* text_lines_json,
                             McpBuf* highlights_json, bool* has_highlights) {
  mcp_buf_append_char(text_lines_json, '[');
  mcp_buf_append_char(highlights_json, '[');

  McpBuf line_buf;
  McpBuf span_buf;
  mcp_buf_init(&line_buf);
  mcp_buf_init(&span_buf);

  for (int r = start_row; r < apple_text_rows; ++r) {
    mcp_buf_clear(&line_buf);
    mcp_buf_clear(&span_buf);
    bool in_span = false;
    const char* span_style = NULL;
    int span_col = 0;
    int span_chars = 0;

    for (int c = 0; c < cols; ++c) {
      char utf8[8];
      const char* style = "normal";
      decode_apple_cell(cells[(r * apple_text_cols) + c], alt_charset, utf8,
                        &style);
      mcp_buf_append_str(&line_buf, utf8);

      if (strcmp(style, "normal") == 0) {
        if (in_span) {
          append_highlight_span(highlights_json, has_highlights, r, span_col,
                                span_chars, span_style, &span_buf);
          in_span = false;
        }
        continue;
      }

      if (in_span && strcmp(span_style, style) == 0) {
        ++span_chars;
        mcp_buf_append_str(&span_buf, utf8);
        continue;
      }

      if (in_span) {
        append_highlight_span(highlights_json, has_highlights, r, span_col,
                              span_chars, span_style, &span_buf);
      }
      in_span = true;
      span_style = style;
      span_col = c;
      span_chars = 1;
      mcp_buf_clear(&span_buf);
      mcp_buf_append_str(&span_buf, utf8);
    }

    if (in_span) {
      append_highlight_span(highlights_json, has_highlights, r, span_col,
                            span_chars, span_style, &span_buf);
    }

    /* Trim trailing ASCII spaces. */
    while (line_buf.len > 0 && line_buf.data[line_buf.len - 1U] == ' ') {
      --line_buf.len;
      line_buf.data[line_buf.len] = '\0';
    }
    if (r > start_row) {
      mcp_buf_append_char(text_lines_json, ',');
    }
    mcp_buf_append_json_str(text_lines_json,
                            line_buf.data != NULL ? line_buf.data : "",
                            line_buf.len);
  }

  mcp_buf_append_char(text_lines_json, ']');
  mcp_buf_append_char(highlights_json, ']');
  bool ok = !line_buf.oom && !span_buf.oom && !text_lines_json->oom &&
            !highlights_json->oom;
  mcp_buf_free(&line_buf);
  mcp_buf_free(&span_buf);
  return ok;
}

bool mcp_screen_build_observation(const char* ctrl_json, McpBuf* structured_out,
                                  McpBuf* png_b64_out, McpBuf* err_out) {
  mcp_buf_clear(structured_out);
  mcp_buf_clear(png_b64_out);

  McpBuf mode_str;
  McpBuf video_mode;
  McpBuf cells_b64;
  McpBuf pixels_b64;
  mcp_buf_init(&mode_str);
  mcp_buf_init(&video_mode);
  mcp_buf_init(&cells_b64);
  mcp_buf_init(&pixels_b64);

  bool is_text = true;
  bool is_mixed = false;
  bool is_hires = false;
  bool is_dhires = false;
  bool is_80col = false;
  bool is_page2 = false;
  bool alt_charset = false;
  bool paused = false;
  bool turbo = false;
  bool drives_busy = false;
  int cursor_x = 0;
  int cursor_y = 0;
  int img_w = 0;
  int img_h = 0;

  mcp_json_get_string(ctrl_json, "mode", &mode_str);
  mcp_json_get_string(ctrl_json, "video_mode", &video_mode);
  mcp_json_get_bool(ctrl_json, "is_text", &is_text);
  mcp_json_get_bool(ctrl_json, "is_mixed", &is_mixed);
  mcp_json_get_bool(ctrl_json, "is_hires", &is_hires);
  mcp_json_get_bool(ctrl_json, "is_dhires", &is_dhires);
  mcp_json_get_bool(ctrl_json, "is_80col", &is_80col);
  mcp_json_get_bool(ctrl_json, "is_page2", &is_page2);
  mcp_json_get_bool(ctrl_json, "alt_charset", &alt_charset);
  mcp_json_get_bool(ctrl_json, "paused", &paused);
  mcp_json_get_bool(ctrl_json, "turbo", &turbo);
  mcp_json_get_bool(ctrl_json, "drives_busy", &drives_busy);
  mcp_json_get_int(ctrl_json, "cursor_x", &cursor_x);
  mcp_json_get_int(ctrl_json, "cursor_y", &cursor_y);
  mcp_json_get_int(ctrl_json, "image_width", &img_w);
  mcp_json_get_int(ctrl_json, "image_height", &img_h);
  mcp_json_get_string(ctrl_json, "cells_b64", &cells_b64);
  mcp_json_get_string(ctrl_json, "pixels_rgb24_b64", &pixels_b64);
  if (mode_str.oom || video_mode.oom || cells_b64.oom || pixels_b64.oom) {
    mcp_buf_append_str(err_out, "out of memory parsing screen state");
    goto fail;
  }

  const int cols = is_80col ? 80 : 40;
  const int page = is_page2 ? 2 : 1;

  McpBuf text_lines_json;
  McpBuf highlights_json;
  mcp_buf_init(&text_lines_json);
  mcp_buf_init(&highlights_json);
  bool has_text_lines = false;
  bool has_highlights = false;

  if ((is_text || is_mixed) && cells_b64.len > 0) {
    uint8_t* cells = NULL;
    size_t cells_len = 0;
    if (!mcp_base64_decode(cells_b64.data, cells_b64.len, &cells, &cells_len) ||
        cells_len < ((size_t)apple_text_rows * (size_t)apple_text_cols)) {
      free(cells);
      mcp_buf_append_str(err_out, "failed to decode text cells");
      goto fail;
    }

    has_text_lines = true;
    const int start_row = (!is_text && is_mixed) ? 20 : 0;
    bool text_ok =
        decode_text_rows(cells, cols, start_row, alt_charset, &text_lines_json,
                         &highlights_json, &has_highlights);
    free(cells);
    if (!text_ok) {
      mcp_buf_append_str(err_out, "out of memory formatting text screen");
      goto fail;
    }
  }

  if (!is_text && pixels_b64.len > 0 && img_w > 0 && img_h > 0) {
    uint8_t* rgb = NULL;
    size_t rgb_len = 0;
    if (!mcp_base64_decode(pixels_b64.data, pixels_b64.len, &rgb, &rgb_len)) {
      mcp_buf_append_str(err_out, "failed to decode pixel buffer");
      goto fail;
    }
    bool png_ok =
        mcp_png_encode_rgb24_b64(rgb, rgb_len, img_w, img_h, png_b64_out);
    free(rgb);
    if (!png_ok) {
      mcp_buf_append_str(err_out, "failed to encode PNG image");
      goto fail;
    }
  }

  mcp_buf_append_str(structured_out, "{\"mode\":");
  mcp_buf_append_json_cstr(structured_out,
                           mode_str.data != NULL ? mode_str.data : "text40");
  mcp_buf_append_str(structured_out, ",\"columns\":");
  mcp_buf_append_int(structured_out, cols);
  mcp_buf_append_str(structured_out, ",\"rows\":");
  mcp_buf_append_int(structured_out, apple_text_rows);
  mcp_buf_append_str(structured_out, ",\"page\":");
  mcp_buf_append_int(structured_out, page);
  mcp_buf_append_str(structured_out, ",\"cursor\":{\"x\":");
  mcp_buf_append_int(structured_out, cursor_x);
  mcp_buf_append_str(structured_out, ",\"y\":");
  mcp_buf_append_int(structured_out, cursor_y);
  mcp_buf_append_str(structured_out, "},\"paused\":");
  mcp_buf_append_str(structured_out, paused ? "true" : "false");
  mcp_buf_append_str(structured_out, ",\"turbo\":");
  mcp_buf_append_str(structured_out, turbo ? "true" : "false");
  mcp_buf_append_str(structured_out, ",\"drives_busy\":");
  mcp_buf_append_str(structured_out, drives_busy ? "true" : "false");
  mcp_buf_append_str(structured_out, ",\"text_lines\":");
  if (has_text_lines) {
    mcp_buf_append_bytes(structured_out, text_lines_json.data,
                         text_lines_json.len);
  } else {
    mcp_buf_append_str(structured_out, "null");
  }
  if (has_highlights) {
    mcp_buf_append_str(structured_out, ",\"highlights\":");
    mcp_buf_append_bytes(structured_out, highlights_json.data,
                         highlights_json.len);
  }
  mcp_buf_append_str(structured_out, ",\"graphics\":");
  if (!is_text) {
    const char* kind = "hires";
    int nw = hires_native_w;
    int nh = hires_full_h;
    native_graphics_info(is_hires, is_dhires, is_80col, is_mixed, &kind, &nw,
                         &nh);
    mcp_buf_append_str(structured_out, "{\"kind\":");
    mcp_buf_append_json_cstr(structured_out, kind);
    mcp_buf_append_str(structured_out, ",\"native_width\":");
    mcp_buf_append_int(structured_out, nw);
    mcp_buf_append_str(structured_out, ",\"native_height\":");
    mcp_buf_append_int(structured_out, nh);
    mcp_buf_append_str(structured_out, ",\"image_width\":");
    mcp_buf_append_int(structured_out, img_w);
    mcp_buf_append_str(structured_out, ",\"image_height\":");
    mcp_buf_append_int(structured_out, img_h);
    mcp_buf_append_str(structured_out, ",\"video_mode\":");
    mcp_buf_append_json_cstr(structured_out, video_mode.data != NULL
                                                 ? video_mode.data
                                                 : "color_standard");
    mcp_buf_append_str(structured_out, ",\"region\":");
    mcp_buf_append_json_cstr(structured_out, is_mixed ? "top_mixed" : "full");
    mcp_buf_append_char(structured_out, '}');
  } else {
    mcp_buf_append_str(structured_out, "null");
  }
  mcp_buf_append_char(structured_out, '}');

  mcp_buf_free(&text_lines_json);
  mcp_buf_free(&highlights_json);
  mcp_buf_free(&mode_str);
  mcp_buf_free(&video_mode);
  mcp_buf_free(&cells_b64);
  mcp_buf_free(&pixels_b64);
  return !structured_out->oom && !png_b64_out->oom;

fail:
  mcp_buf_free(&text_lines_json);
  mcp_buf_free(&highlights_json);
  mcp_buf_free(&mode_str);
  mcp_buf_free(&video_mode);
  mcp_buf_free(&cells_b64);
  mcp_buf_free(&pixels_b64);
  return false;
}
