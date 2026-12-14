// SPDX-License-Identifier: GPL-2.0-only
#include "Debugger_Display.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "Debug.h"
#include "Debugger_Assembler.h"
#include "Debugger_Cmd_Window.h"
#include "Debugger_Color.h"
#include "Debugger_Console.h"
#include "Debugger_Memory.h"
#include "Debugger_Types.h"
#include "apple2/Memory.h"
#include "apple2/Video.h"
#include "charset40.xpm"  // US/default
#include "core/CoreState.h"
#include "core/LinAppleCore.h"
#include "core/Util_Text.h"
#include "frontends/common/VideoStretch.h"
#include "frontends/common/VideoSurface.h"

constexpr uint8_t DEBUG_FORCE_DISPLAY = 0;

// Globals __________________________________________________________________

VideoSurface* debug_screen = nullptr;
static VideoSurface* debug_charset = nullptr;

ColorRef console_brush_fg = WHITE;
ColorRef console_brush_bg = BLACK;

FontConfig font_config[NUM_FONTS];
char debugger_virtual_text_screen[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                 [DEBUG_VIRTUAL_TEXT_WIDTH];
ColorRef debugger_virtual_text_screen_fg[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                        [DEBUG_VIRTUAL_TEXT_WIDTH];
ColorRef debugger_virtual_text_screen_bg[DEBUG_VIRTUAL_TEXT_HEIGHT]
                                        [DEBUG_VIRTUAL_TEXT_WIDTH];

int display_memory_lines = 8;
VideoScannerDisplayInfo video_scanner_display_info;

// Prototypes _______________________________________________________________

extern auto DisasmInit() -> void;
extern auto CmdSymbolsClear(SymbolTable_Index_e eSymbolTable) -> UpdateResult;
extern auto frame_refresh_status(int) -> void;

auto DrawSubWindow_IO(UpdateResult /*unused*/) -> void {}

// Implementation ___________________________________________________________

//===========================================================================

constexpr float MIN_VIEWPORT_SCALE = 0.01F;

auto AllocateDebuggerMemDC() -> void {
  if (!debug_screen) {
    debug_screen = video_create_surface(DISPLAY_WIDTH, DISPLAY_HEIGHT, 1);
    if (debug_screen) {
      VideoColor* pal = video_get_output_palette();
      if (pal) {
        memcpy(debug_screen->palette.data(), pal,
               video_palette_size * sizeof(VideoColor));
      }
    }
    debug_charset = video_load_xpm(charset40_xpm);
  }
}

auto ReleaseDebuggerMemDC() -> void {}

auto GetDebugViewPortScale(float* x, float* y) -> void {
  if (!debug_screen) {
    *x = 1.0F;
    *y = 1.0F;
    return;
  }
  float f = (static_cast<float>(debug_screen->w)) / SCREEN_WIDTH;
  *x = (f > MIN_VIEWPORT_SCALE) ? f : MIN_VIEWPORT_SCALE;
  f = (static_cast<float>(debug_screen->h)) / SCREEN_HEIGHT;
  *y = (f > MIN_VIEWPORT_SCALE) ? f : MIN_VIEWPORT_SCALE;
}

// Font: Apple Text
auto DebuggerSetColorFG(ColorRef nRGB) -> void { console_brush_fg = nRGB; }

// Font: GDI/Console
auto DebuggerSetColorBG(ColorRef nRGB, bool bTransparent) -> void {
  (void)bTransparent;
  console_brush_bg = nRGB;
}

auto FillRect(const Rect* r, int Brush) -> void {
  if (!r) {
    return;
  }
  int col_start = 0;
  int col_end = 0;
  int row_start = 0;
  int row_end = 0;

  if (r->top >= window_config[WINDOW_CONSOLE].top) {
    col_start = r->left / APPLE_FONT_WIDTH;
    col_end = (r->right + APPLE_FONT_WIDTH - 1) / APPLE_FONT_WIDTH;
    row_start =
        (window_config[WINDOW_CONSOLE].top / CONSOLE_FONT_HEIGHT) +
        ((r->top - window_config[WINDOW_CONSOLE].top) / APPLE_FONT_HEIGHT);
    row_end = (window_config[WINDOW_CONSOLE].top / CONSOLE_FONT_HEIGHT) +
              ((r->bottom - window_config[WINDOW_CONSOLE].top +
                APPLE_FONT_HEIGHT - 1) /
               APPLE_FONT_HEIGHT);
  } else {
    col_start = r->left / CONSOLE_FONT_WIDTH;
    col_end = (r->right + CONSOLE_FONT_WIDTH - 1) / CONSOLE_FONT_WIDTH;
    row_start = r->top / CONSOLE_FONT_HEIGHT;
    row_end = (r->bottom + CONSOLE_FONT_HEIGHT - 1) / CONSOLE_FONT_HEIGHT;
  }

  for (int y = row_start; y < row_end; ++y) {
    for (int x = col_start; x < col_end; ++x) {
      if (x >= 0 && x < DEBUG_VIRTUAL_TEXT_WIDTH && y >= 0 &&
          y < DEBUG_VIRTUAL_TEXT_HEIGHT) {
        debugger_virtual_text_screen[y][x] = ' ';
        debugger_virtual_text_screen_fg[y][x] = console_brush_fg;
        debugger_virtual_text_screen_bg[y][x] = Brush;
      }
    }
  }
  if (debug_screen) {
    rectangle(debug_screen, r->left, r->top, r->right - r->left,
              r->bottom - r->top, Brush);
  }
}

auto PrintGlyph(int x, int y, int glyph) -> void {
  char g = static_cast<char>(glyph);
  int ySrc = 64;

  if (glyph < 32) {
    // mouse text
    g -= 32;
    ySrc = 48;
  } else if ((glyph >= '@') && (glyph <= '_')) {
    g -= '@';
  } else if ((glyph >= ' ') && (glyph <= '?')) {
    g += 32 - ' ';
  } else if ((glyph >= '`') && (static_cast<uint8_t>(glyph) <= 127)) {
    g += (6 * 16) - '`';
  }

  int xSrc = (g & 0x0F) * CONSOLE_FONT_GRID_X;
  ySrc += ((g >> 4) * CONSOLE_FONT_GRID_Y);

  {
    int col = x / CONSOLE_FONT_WIDTH;
    int row = y / CONSOLE_FONT_HEIGHT;

    if (y >= window_config[WINDOW_CONSOLE].top) {
      col = x / APPLE_FONT_WIDTH;
      row = (window_config[WINDOW_CONSOLE].top / CONSOLE_FONT_HEIGHT) +
            ((y - window_config[WINDOW_CONSOLE].top) / APPLE_FONT_HEIGHT);
    }

    if ((col >= 0) && (col < DEBUG_VIRTUAL_TEXT_WIDTH) && (row >= 0) &&
        (row < DEBUG_VIRTUAL_TEXT_HEIGHT)) {
      debugger_virtual_text_screen[row][col] = glyph;
      debugger_virtual_text_screen_fg[row][col] = console_brush_fg;
      debugger_virtual_text_screen_bg[row][col] = console_brush_bg;
    }
  }

  uint32_t hBrush = console_brush_fg;
  uint32_t hBgBrush = console_brush_bg;
  if (debug_screen && debug_charset) {
    VideoRect srcrect = {xSrc, ySrc, CONSOLE_FONT_WIDTH, CONSOLE_FONT_HEIGHT};
    VideoRect dstrect = {x, y, CONSOLE_FONT_WIDTH, CONSOLE_FONT_HEIGHT};
    video_soft_stretch_mono8(debug_charset, &srcrect, debug_screen, &dstrect,
                             hBrush, hBgBrush);
  }
}

static auto DebuggerPrint(int x, int y, const char* text) -> void {
  if (!text) {
    return;
  }
  const int nLeft = x;
  char c = 0;
  const char* p = text;

  while ((c = *p) != 0) {
    if (c == '\n') {
      x = nLeft;
      y += CONSOLE_FONT_HEIGHT;
      p++;
      continue;
    }
    c &= 0x7F;
    PrintGlyph(x, y, c);
    x += CONSOLE_FONT_WIDTH;
    p++;
  }
}

static auto DebuggerPrintColor(int x, int y, const ConChar* text) -> void {
  int nLeft = x;
  ConChar g = 0;
  const ConChar* src_ptr = text;

  if (!text) {
    return;
  }

  while ((g = (*src_ptr)) != 0) {
    if (g == '\n') {
      x = nLeft;
      y += CONSOLE_FONT_HEIGHT;
      src_ptr++;
      continue;
    }

    if (ConsoleColor_IsColorOrMouse(g)) {
      if (ConsoleColor_IsColor(g)) {
        DebuggerSetColorFG(ConsoleColor_GetColor(g));
      }
      g = static_cast<unsigned char>(ConsoleChar_GetChar(g));
    }

    PrintGlyph(x, y, static_cast<char>(g & CONSOLE_COLOR_MASK));
    x += CONSOLE_FONT_WIDTH;
    src_ptr++;
  }
}

auto can_draw_debugger() -> bool {
  return (system_state.mode == app_mode_debug) ||
         (system_state.mode == app_mode_stepping);
}

auto PrintText(const char* text, Rect& rRect) -> int {
  if (!text) {
    return 0;
  }
  int nLen = static_cast<int>(strlen(text));

  if (debug_screen) {
    Rect textRect = rRect;
    textRect.right = textRect.left + (nLen * CONSOLE_FONT_WIDTH);
    rectangle(debug_screen, textRect.left, textRect.top,
              textRect.right - textRect.left, textRect.bottom - textRect.top,
              console_brush_bg);
  }

  DebuggerPrint(rRect.left, rRect.top, text);
  return nLen;
}

auto PrintTextColor(const ConChar* text, Rect& rRect) -> void {
  if (!text) {
    return;
  }
  if (debug_screen) {
    int nLen = 0;
    const ConChar* p = text;
    while ((*p) != 0) {
      if (!ConsoleColor_IsColorOrMouse(*p) && *p != '\n') {
        nLen++;
      }
      p++;
    }
    Rect textRect = rRect;
    textRect.right = textRect.left + (nLen * CONSOLE_FONT_WIDTH);
    rectangle(debug_screen, textRect.left, textRect.top,
              textRect.right - textRect.left, textRect.bottom - textRect.top,
              console_brush_bg);
  }

  DebuggerPrintColor(rRect.left, rRect.top, text);
}

auto PrintTextCursorX(const char* text, Rect& rRect) -> int {
  int nChars = 0;
  if (text) {
    nChars = PrintText(text, rRect);
    int nFontWidth = CONSOLE_FONT_WIDTH;
    rRect.left += (nFontWidth * nChars);
  }
  return nChars;
}

auto PrintTextCursorY(const char* text, Rect& rRect) -> int {
  int nChars = PrintText(text, rRect);
  rRect.top += CONSOLE_FONT_HEIGHT;
  rRect.bottom += CONSOLE_FONT_HEIGHT;
  return nChars;
}

//===========================================================================
static auto DebuggerDrawChar(int x, int y, char ch) -> void {
  PrintGlyph(x, y, ch);
}

// Font: Apple Text
static auto DebuggerDrawText(int x, int y, const char* text) -> void {
  if (!text) {
    return;
  }
  const char* src_ptr = text;
  int xCur = x;
  while (src_ptr && ((*src_ptr) != 0)) {
    DebuggerDrawChar(xCur, y, *src_ptr);
    xCur += APPLE_FONT_WIDTH;
    src_ptr++;
  }
}

//===========================================================================
//===========================================================================
static auto DebuggerDrawCursor(int x, int y, char ch) -> void {
  PrintGlyph(x, y, ch);
}

//===========================================================================
auto DrawConsoleCursor() -> void {
  DebuggerSetColorFG(WHITE);
  DebuggerSetColorBG(BLACK, false);

  DebuggerDrawCursor(
      window_config[WINDOW_CONSOLE].left +
          ((console_input_chars + console_prompt_len) * APPLE_FONT_WIDTH),
      window_config[WINDOW_CONSOLE].bottom - APPLE_FONT_HEIGHT,
      console_cursor[0]);
}

//===========================================================================
auto DrawConsoleInput() -> void {
  DebuggerSetColorFG(WHITE);
  DebuggerSetColorBG(BLACK, false);

  // Draw: Prompt + Input
  DebuggerDrawText(window_config[WINDOW_CONSOLE].left,
                   window_config[WINDOW_CONSOLE].bottom - APPLE_FONT_HEIGHT,
                   console_input);

  // Draw cursor right after input text
  DebuggerDrawCursor(
      window_config[WINDOW_CONSOLE].left +
          ((console_input_chars + console_prompt_len) * APPLE_FONT_WIDTH),
      window_config[WINDOW_CONSOLE].bottom - APPLE_FONT_HEIGHT,
      console_cursor[0]);

  // Clear rest of line
  DebuggerSetColorFG(WHITE);
  VideoRect r{};
  r.x = window_config[WINDOW_CONSOLE].left +
        ((console_input_chars + console_prompt_len + 1) * APPLE_FONT_WIDTH);
  r.y = window_config[WINDOW_CONSOLE].bottom - APPLE_FONT_HEIGHT;
  r.w = window_config[WINDOW_CONSOLE].right - r.x;
  r.h = APPLE_FONT_HEIGHT;

  int col_start = r.x / APPLE_FONT_WIDTH;
  int row = (window_config[WINDOW_CONSOLE].top / CONSOLE_FONT_HEIGHT) +
            ((r.y - window_config[WINDOW_CONSOLE].top) / APPLE_FONT_HEIGHT);
  for (int col = col_start; col < DEBUG_VIRTUAL_TEXT_WIDTH; ++col) {
    if (col >= 0 && col < DEBUG_VIRTUAL_TEXT_WIDTH && row >= 0 &&
        row < DEBUG_VIRTUAL_TEXT_HEIGHT) {
      debugger_virtual_text_screen[row][col] = ' ';
      debugger_virtual_text_screen_fg[row][col] = WHITE;
      debugger_virtual_text_screen_bg[row][col] = BLACK;
    }
  }

  if (debug_screen) {
    rectangle(debug_screen, r.x, r.y, r.w, r.h, BLACK);
  }
}

//===========================================================================
auto DrawConsoleLine(const ConChar* text, int y_pos) -> void {
  int x = window_config[WINDOW_CONSOLE].left;
  int y = window_config[WINDOW_CONSOLE].top + (y_pos * APPLE_FONT_HEIGHT);

  const ConChar* src_ptr = text;
  ConChar g = 0;

  if (!text) {
    // Clear line
    int col_start = x / APPLE_FONT_WIDTH;
    int row = (window_config[WINDOW_CONSOLE].top / CONSOLE_FONT_HEIGHT) + y_pos;
    for (int col = col_start; col < DEBUG_VIRTUAL_TEXT_WIDTH; ++col) {
      if (col >= 0 && col < DEBUG_VIRTUAL_TEXT_WIDTH && row >= 0 &&
          row < DEBUG_VIRTUAL_TEXT_HEIGHT) {
        debugger_virtual_text_screen[row][col] = ' ';
        debugger_virtual_text_screen_fg[row][col] = console_brush_fg;
        debugger_virtual_text_screen_bg[row][col] = BLACK;
      }
    }

    if (debug_screen) {
      rectangle(debug_screen, x, y, window_config[WINDOW_CONSOLE].right - x,
                APPLE_FONT_HEIGHT, BLACK);
    }
    return;
  }

  while (src_ptr && ((g = *src_ptr) != 0)) {
    DebuggerSetColorFG(ConsoleColor_GetColor(g));
    DebuggerDrawChar(x, y, ConsoleChar_GetChar(g));
    x += APPLE_FONT_WIDTH;
    src_ptr++;
  }
}

auto GetConsoleTopPixels(int y) -> int {
  return window_config[WINDOW_CONSOLE].top + (y * CONSOLE_FONT_HEIGHT);
}

auto ColorizeFlags(bool bSet, int bg_default, int fg_default) -> void {
  if (bSet) {
    DebuggerSetColorBG(DebuggerGetColor(BG_INFO_INVERSE));
    DebuggerSetColorFG(DebuggerGetColor(FG_INFO_INVERSE));
  } else {
    DebuggerSetColorBG(DebuggerGetColor(bg_default));
    DebuggerSetColorFG(DebuggerGetColor(fg_default));
  }
}

auto DrawSubWindow_Info(UpdateResult bUpdate, int iWindow) -> void {
  if (window_this == WINDOW_CONSOLE) {
    return;
  }

  (void)bUpdate;
  (void)iWindow;
  DrawRegisters(0);
  DrawStack(10);
  DrawMemory(20, 0);
  DrawMemory(30, 1);
  DrawSoftSwitches(16);
}

auto ColorizeSpecialChar(char* sText, uint8_t nData, const MemoryView iView,
                         const int iAsciBackground, const int iTextForeground,
                         const int iHighBackground, const int iHighForeground,
                         const int iCtrlBackground, const int iCtrlForeground)
    -> char {
  (void)iView;
  (void)iAsciBackground;
  (void)iTextForeground;
  (void)iHighBackground;
  (void)iHighForeground;
  (void)iCtrlBackground;
  (void)iCtrlForeground;
  bool bCtrlBit = false;

  uint8_t nByte = (nData & 0x7F);
  if (nByte < 0x20) {
    bCtrlBit = true;
  }

  char nChar = static_cast<char>(nByte);
  if (bCtrlBit) {
    nChar += '@';
  }

  if (sText) {
    snprintf(sText, 2, "%c", nChar);
  }
  return nChar;
}

static auto FormatCharTxtHigh(const uint8_t b, bool* pWasHi_) -> char {
  if (pWasHi_) {
    *pWasHi_ = (b > 0x7F);
  }
  return b & 0x7F;
}

static auto FormatCharTxtCtrl(const uint8_t b, bool* pWasCtrl_) -> char {
  if (pWasCtrl_) {
    *pWasCtrl_ = (b < 0x20);
  }
  return (b < 0x20) ? b + '@' : b;
}

auto FormatChar4Font(uint8_t b, bool* pWasHi_, bool* pWasLo_) -> char {
  uint8_t b1 = FormatCharTxtHigh(b, pWasHi_);
  return FormatCharTxtCtrl(b1, pWasLo_);
}

static const char* config_branch_indicator_up[NUM_DISASM_BRANCH_TYPES] = {
    " ",
    "^",
    "\x8B",
};
static const char* config_branch_indicator_equal[NUM_DISASM_BRANCH_TYPES] = {
    " ",
    "=",
    "\x88",
};
static const char* config_branch_indicator_down[NUM_DISASM_BRANCH_TYPES] = {
    " ",
    "v",
    "\x8A",
};

static auto FormatCharCopyWrapped(char* pDst, uint16_t nStart, const int nLen)
    -> char* {
  for (int i = 0; i < nLen; i++) {
    *pDst++ =
        FormatCharTxtCtrl(mem[static_cast<uint16_t>(nStart + i)], nullptr);
  }
  return pDst;
}

auto FormatOpcodeBytes(uint16_t nBaseAddress, DisasmLine& line_) -> void {
  int nOpbyte = line_.nOpbyte;

  char* pDst = line_.sOpCodes;
  int nMaxOpBytes = nOpbyte;
  nMaxOpBytes = std::min(nMaxOpBytes, MAX_OPCODES);

  for (int byte = 0; byte < nMaxOpBytes; byte++) {
    uint8_t nMem = *(mem + static_cast<uint16_t>(nBaseAddress + byte));
    snprintf(pDst, 3, "%02X", nMem);
    pDst += 2;

    if (config_disasm_opcode_spaces) {
      *pDst = ' ';
      *(pDst + 1) = '\0';
      pDst++;
    }
  }
}

auto FormatNopcodeBytes(uint16_t nBaseAddress, DisasmLine& line_) -> void {
  char* pDst = line_.sTarget;
  uint32_t nStartAddress = line_.pDisasmData->nStartAddress;
  uint32_t nEndAddress = line_.pDisasmData->nEndAddress;
  int nDisplayLen = nEndAddress - nBaseAddress + 1;
  int len = nDisplayLen;

  for (int byte = 0; byte < line_.nOpbyte;) {
    uint8_t nTarget8 = *(mem + static_cast<uint16_t>(nBaseAddress + byte));
    uint16_t nTarget16 =
        *(mem + static_cast<uint16_t>(nBaseAddress + byte)) |
        (*(mem + static_cast<uint16_t>(nBaseAddress + byte + 1)) << 8);

    switch (line_.iNoptype) {
      case NOP_BYTE_1:
      case NOP_BYTE_2:
      case NOP_BYTE_4:
      case NOP_BYTE_8:
        snprintf(pDst, 3, "%02X", nTarget8);
        pDst += 2;
        byte++;
        if ((line_.iNoptype == NOP_BYTE_1) && (byte < line_.nOpbyte)) {
          *pDst++ = ',';
        }

        break;
      case NOP_WORD_1:
      case NOP_WORD_2:
      case NOP_WORD_4:
        snprintf(pDst, 5, "%04X", nTarget16);
        pDst += 4;
        byte += 2;
        if (byte < line_.nOpbyte) {
          *pDst++ = ',';
        }
        break;
      case NOP_ADDRESS:
        byte += 2;
        break;
      case NOP_STRING_APPLESOFT:
        byte = line_.nOpbyte;
        for (int i = 0; i < byte; i++) {
          pDst[i] =
              static_cast<char>(mem[static_cast<uint16_t>(nBaseAddress + i)]);
        }
        pDst += byte;
        *pDst = 0;
        break;
      case NOP_STRING_APPLE:
        byte = line_.nOpbyte;

        if (len > (MAX_IMMEDIATE_LEN - 2)) {
          if (len > MAX_IMMEDIATE_LEN) {
            len = (MAX_IMMEDIATE_LEN - 3);
          }

          FormatCharCopyWrapped(pDst, static_cast<uint16_t>(nStartAddress),
                                len);
          pDst += len;

          if (nDisplayLen > len) {
            *pDst++ = '.';
            *pDst++ = '.';
            *pDst++ = '.';
          }
        } else {
          *pDst++ = '"';
          pDst = FormatCharCopyWrapped(
              pDst, static_cast<uint16_t>(nStartAddress), len);
          *pDst++ = '"';
        }

        *pDst = 0;
        break;
      default:
        byte++;
        break;
    }
  }
}

auto GetTargets_IgnoreDirectJSRJMP(const uint8_t opcode, int& nTargetPointer)
    -> void {
  if (opcode == OPCODE_JSR || opcode == OPCODE_JMP_A) {
    nTargetPointer = NO_6502_TARGET;
  }
}

auto GetDisassemblyLine(uint16_t nBaseAddress, DisasmLine& line_) -> int {
  line_.Clear();

  int opcode = 0;
  int iOpmode = 0;
  int nOpbyte = 0;

  opcode = GetOpmodeOpbyte(nBaseAddress, iOpmode, nOpbyte, &line_.pDisasmData);
  const DisasmData* data = line_.pDisasmData;

  line_.opcode = opcode;
  line_.iOpmode = iOpmode;
  line_.nOpbyte = nOpbyte;

  if (iOpmode == AM_M) {
    line_.bTargetImmediate = true;
  }

  if ((iOpmode >= AM_IZX) && (iOpmode <= AM_NA)) {
    line_.bTargetIndirect = true;
  }

  if ((iOpmode >= AM_IZX) && (iOpmode <= AM_NZY)) {
    line_.bTargetIndexed = true;
  }

  if (((iOpmode >= AM_A) && (iOpmode <= AM_ZY)) || line_.bTargetIndirect) {
    line_.bTargetValue = true;
  }

  if ((iOpmode == AM_AX) || (iOpmode == AM_ZX) || (iOpmode == AM_IZX) ||
      (iOpmode == AM_IAX)) {
    line_.bTargetX = true;
  }

  if ((iOpmode == AM_AY) || (iOpmode == AM_ZY) || (iOpmode == AM_NZY)) {
    line_.bTargetY = true;
  }

  unsigned int nMinBytesLen =
      (MAX_OPCODES * (2 + static_cast<int>(config_disasm_opcode_spaces)));

  int bDisasmFormatFlags = 0;
  uint16_t nTarget = 0;

  if ((iOpmode != AM_IMPLIED) && (iOpmode != AM_1) && (iOpmode != AM_2) &&
      (iOpmode != AM_3)) {
    if (data) {
      nTarget = data->nTargetAddress;
    } else {
      nTarget = *(mem + static_cast<uint16_t>(nBaseAddress + 1)) |
                (*(mem + static_cast<uint16_t>(nBaseAddress + 2)) << 8);
      if (nOpbyte == 2) {
        nTarget &= 0xFF;
      }
    }

    if (iOpmode == AM_R) {
      line_.bTargetRelative = true;
      nTarget = nBaseAddress + 2 +
                static_cast<int>(static_cast<signed char>(nTarget));
      line_.nTarget = nTarget;
      snprintf(line_.sTargetValue, sizeof(line_.sTargetValue), "%04X",
               nTarget & 0xFFFF);
      bDisasmFormatFlags |= DISASM_FORMAT_BRANCH;

      if (nTarget < nBaseAddress) {
        snprintf(line_.sBranch, sizeof(line_.sBranch), "%s",
                 config_branch_indicator_up[config_disasm_branch_type]);
      } else if (nTarget > nBaseAddress) {
        snprintf(line_.sBranch, sizeof(line_.sBranch), "%s",
                 config_branch_indicator_down[config_disasm_branch_type]);
      } else {
        snprintf(line_.sBranch, sizeof(line_.sBranch), "%s",
                 config_branch_indicator_equal[config_disasm_branch_type]);
      }
    }

    if ((iOpmode == AM_A) || (iOpmode == AM_Z) || (iOpmode == AM_AX) ||
        (iOpmode == AM_AY) || (iOpmode == AM_ZX) || (iOpmode == AM_ZY) ||
        (iOpmode == AM_R) || (iOpmode == AM_IZX) || (iOpmode == AM_IAX) ||
        (iOpmode == AM_NZY) || (iOpmode == AM_NZ) || (iOpmode == AM_NA)) {
      line_.nTarget = nTarget;
      const char* pTargetStr = nullptr;
      const char* pSymbol = FindSymbolFromAddress(nTarget);

      if (data && (data->bSymbolLookup == 0)) {
        pSymbol = nullptr;
      }

      if (pSymbol) {
        bDisasmFormatFlags |= DISASM_FORMAT_SYMBOL;
        pTargetStr = pSymbol;
      }

      if ((bDisasmFormatFlags & DISASM_FORMAT_SYMBOL) == 0) {
        pSymbol = FindSymbolFromAddress(nTarget - 1);
        if (pSymbol) {
          bDisasmFormatFlags |= DISASM_FORMAT_SYMBOL;
          bDisasmFormatFlags |= DISASM_FORMAT_OFFSET;
          pTargetStr = pSymbol;
          line_.nTargetOffset = +1;
        }
      }

      if (((bDisasmFormatFlags & DISASM_FORMAT_SYMBOL) == 0) || data) {
        pSymbol = FindSymbolFromAddress(nTarget + 1);
        if (pSymbol) {
          bDisasmFormatFlags |= DISASM_FORMAT_SYMBOL;
          bDisasmFormatFlags |= DISASM_FORMAT_OFFSET;
          pTargetStr = pSymbol;
          line_.nTargetOffset = -1;
        }
      }

      if ((bDisasmFormatFlags & DISASM_FORMAT_SYMBOL) == 0) {
        pTargetStr = FormatAddress(nTarget, (iOpmode != AM_R) ? nOpbyte : 3);
      }

      if ((bDisasmFormatFlags & DISASM_FORMAT_OFFSET) != 0) {
        int nAbsTargetOffset = (line_.nTargetOffset > 0) ? line_.nTargetOffset
                                                         : -line_.nTargetOffset;
        snprintf(line_.sTargetOffset, sizeof(line_.sTargetOffset), "%d",
                 nAbsTargetOffset);
      }
      snprintf(line_.sTarget, sizeof(line_.sTarget), "%s", pTargetStr);

      int nTargetPartial = 0;
      int nTargetPartial2 = 0;
      int nTargetPointer = 0;
      uint16_t nTargetValue = 0;
      GetTargets(nBaseAddress, &nTargetPartial, &nTargetPartial2,
                 &nTargetPointer, nullptr);
      GetTargets_IgnoreDirectJSRJMP(opcode, nTargetPointer);

      if (nTargetPointer != NO_6502_TARGET) {
        bDisasmFormatFlags |= DISASM_FORMAT_TARGET_POINTER;
        nTargetValue = *(mem + nTargetPointer) |
                       (*(mem + ((nTargetPointer + 1) & 0xffff)) << 8);

        if ((config_disasm_targets & DISASM_TARGET_ADDR) != 0) {
          snprintf(line_.sTargetPointer, sizeof(line_.sTargetPointer), "%04X",
                   nTargetPointer & 0xFFFF);
        }

        if (opcode != OPCODE_JMP_NA && opcode != OPCODE_JMP_IAX) {
          bDisasmFormatFlags |= DISASM_FORMAT_TARGET_VALUE;
          if ((config_disasm_targets & DISASM_TARGET_VAL) != 0) {
            snprintf(line_.sTargetValue, sizeof(line_.sTargetValue), "%02X",
                     nTargetValue & 0xFF);
          }

          bDisasmFormatFlags |= DISASM_FORMAT_CHAR;
          line_.nImmediate = static_cast<uint8_t>(nTargetValue);

          char ch = FormatCharTxtCtrl(
              FormatCharTxtHigh(line_.nImmediate, nullptr), nullptr);
          snprintf(line_.sImmediate, sizeof(line_.sImmediate), "%c", ch);
        }
      }
    } else if (iOpmode == AM_M) {
      snprintf(line_.sTarget, sizeof(line_.sTarget), "%02X",
               static_cast<unsigned>(nTarget));
      if (iOpmode == AM_M) {
        bDisasmFormatFlags |= DISASM_FORMAT_CHAR;
        line_.nImmediate = static_cast<uint8_t>(nTarget);
        char ch = FormatCharTxtCtrl(
            FormatCharTxtHigh(line_.nImmediate, nullptr), nullptr);
        snprintf(line_.sImmediate, sizeof(line_.sImmediate), "%c", ch);
      }
    }
  }

  snprintf(line_.sAddress, sizeof(line_.sAddress), "%04X", nBaseAddress);
  FormatOpcodeBytes(nBaseAddress, line_);

  if (data) {
    line_.iNoptype = data->eElementType;
    line_.iNopcode = data->iDirective;
    util_safe_strcpy(line_.sMnemonic,
                     assembler_directives[line_.iNopcode].mnemonic,
                     sizeof(line_.sMnemonic));
    FormatNopcodeBytes(nBaseAddress, line_);
  } else {
    util_safe_strcpy(line_.sMnemonic, opcodes[line_.opcode].sMnemonic,
                     sizeof(line_.sMnemonic));
  }

  int nSpaces = strlen(line_.sOpCodes);
  while (nSpaces < static_cast<int>(nMinBytesLen)) {
    util_safe_strncat(line_.sOpCodes, " ", sizeof(line_.sOpCodes));
    nSpaces++;
  }

  return bDisasmFormatFlags;
}

auto FormatAddress(uint16_t address, int nBytes) -> const char* {
  static char sBuffers[4][16];
  static int iBuf = 0;
  char* sAddress = sBuffers[iBuf];
  iBuf = (iBuf + 1) % 4;

  if (nBytes == 1) {
    snprintf(sAddress, sizeof(sBuffers[0]), "%02X", address);
  } else {
    snprintf(sAddress, sizeof(sBuffers[0]), "%04X", address);
  }
  return sAddress;
}

constexpr int CONSOLE_WINDOW_TOP = 256;
constexpr int DEFAULT_DISPLAY_MEMORY_LINES = 8;

auto InitDisasm() -> void {
  for (auto& config : font_config) {
    config.font_width_avg = CONSOLE_FONT_WIDTH;
    config.font_width_max = CONSOLE_FONT_WIDTH;
    config.font_height = CONSOLE_FONT_HEIGHT;
    config.line_height = CONSOLE_FONT_HEIGHT;
  }

  for (auto& i : window_config) {
    i.bSplit = false;
    i.left = 0;
    i.top = 0;
    i.right = DISPLAY_WIDTH;
    i.bottom = DISPLAY_HEIGHT;
  }
  // Hardcoded layout for now, originally loaded from config
  window_config[WINDOW_CONSOLE].top = CONSOLE_WINDOW_TOP;
  console_display_lines =
      (DISPLAY_HEIGHT - CONSOLE_WINDOW_TOP) / CONSOLE_FONT_HEIGHT;
  disasm_win_height = CONSOLE_WINDOW_TOP / CONSOLE_FONT_HEIGHT;
  display_memory_lines = DEFAULT_DISPLAY_MEMORY_LINES;

  ConsoleInputReset();
  WindowUpdateConsoleDisplayedSize();
}

auto DrawWindowBottom(UpdateResult bUpdate, int iWindow) -> void {
  (void)bUpdate;
  (void)iWindow;
}

//===========================================================================
auto UpdateDisplay(UpdateResult bUpdate) -> void {
  static int spDrawMutex = 0;

  if (spDrawMutex != 0) {
    return;
  }

  spDrawMutex = 1;

  AllocateDebuggerMemDC();

  if ((bUpdate & UPDATE_ALL) != 0) {
    memset(debugger_virtual_text_screen, ' ',
           sizeof(debugger_virtual_text_screen));
    for (int y = 0; y < DEBUG_VIRTUAL_TEXT_HEIGHT; ++y) {
      for (int x = 0; x < DEBUG_VIRTUAL_TEXT_WIDTH; ++x) {
        debugger_virtual_text_screen_fg[y][x] = WHITE;
        debugger_virtual_text_screen_bg[y][x] = BLACK;
      }
    }
    if (debug_screen) {
      memset(debug_screen->pixels, 0,
             static_cast<size_t>(debug_screen->pitch) *
                 static_cast<size_t>(debug_screen->h));
    }
  }

  switch (window_this) {
    case WINDOW_CODE:
      DrawWindow_Code(bUpdate);
      break;

    case WINDOW_CONSOLE:
      DrawWindow_Console(bUpdate);
      break;

    case WINDOW_DATA:
      DrawWindow_Data(bUpdate);
      break;

    case WINDOW_IO:
      DrawWindow_IO(bUpdate);
      break;

    case WINDOW_SOURCE:
      DrawWindow_Source(bUpdate);
      break;

    case WINDOW_SYMBOLS:
      DrawWindow_Symbols(bUpdate);
      break;

    case WINDOW_ZEROPAGE:
      DrawWindow_ZeroPage(bUpdate);
      break;

    default:
      break;
  }

  if (((bUpdate & UPDATE_CONSOLE_DISPLAY) != 0) ||
      ((bUpdate & UPDATE_CONSOLE_INPUT) != 0)) {
    DrawSubWindow_Console(bUpdate);
  }

  if (debug_screen) {
    stretch_blt_mem_to_frame_dc();
  }

  spDrawMutex = 0;
}

auto debug_begin() -> void {
  if (system_state.disable_debugger) {
    return;
  }
  // This is called every time the debugger is entered.
  system_state.mode = app_mode_debug;

  debug_initialize();
  AllocateDebuggerMemDC();

  system_state.mode = app_mode_debug;
  frame_refresh_status(draw_title);

  UpdateDisplay(UPDATE_ALL);
}

auto debug_destroy() -> void {
  debug_end();

  for (int iTable = 0; iTable < NUM_SYMBOL_TABLES; iTable++) {
    CmdSymbolsClear(static_cast<SymbolTable_Index_e>(iTable));
  }
}

auto debug_end() -> void {
  if (profiling) {
    ProfileFormat(true, PROFILE_FORMAT_TAB);
    ProfileSave();
  }

  trace_file.reset();

  memory_search_results.erase(memory_search_results.begin(),
                              memory_search_results.end());

  system_state.mode = app_mode_running;

  ReleaseDebuggerMemDC();
}

namespace {
// The caller reads debug_xrgb_buffer after acquire returns, so it has a lock of
// its own and the emulator's video_draw_mutex is only held for the copy.
std::mutex debug_frame_mutex;
std::atomic<std::thread::id> debug_frame_holder{};
std::vector<uint32_t> debug_xrgb_buffer;
uint64_t debug_frame_seq = 0;

auto resolve_debug_color(uint32_t raw, const VideoColor* pal) -> uint32_t {
  if (raw < max_palette_size && pal != nullptr) {
    return (static_cast<uint32_t>(pal[raw].r) << 16U) |
           (static_cast<uint32_t>(pal[raw].g) << 8U) |
           static_cast<uint32_t>(pal[raw].b);
  }
  const uint32_t r = raw & 0xFFU;
  const uint32_t g = (raw >> 8U) & 0xFFU;
  const uint32_t b = (raw >> 16U) & 0xFFU;
  return (r << 16U) | (g << 8U) | b;
}
}  // namespace

auto linapple_debug_is_available() -> bool { return true; }

auto linapple_debug_acquire_frame(LinappleFrameView* out) -> LinappleStatus {
  if (out == nullptr) {
    return linapple_err_invalid_argument;
  }
  if (debug_frame_holder.load() == std::this_thread::get_id()) {
    return linapple_err_busy;
  }
  std::unique_lock<std::mutex> frame_lock(debug_frame_mutex);
  const std::lock_guard<std::recursive_mutex> draw_lock(video_draw_mutex);
  if (debug_screen == nullptr || debug_screen->pixels == nullptr ||
      debug_screen->w <= 0 || debug_screen->h <= 0) {
    return linapple_err_not_found;
  }
  if (debug_screen->bpp != 1 && debug_screen->bpp != 4) {
    return linapple_err_unsupported;
  }
  const size_t w = static_cast<size_t>(debug_screen->w);
  const size_t h = static_cast<size_t>(debug_screen->h);
  const size_t min_pitch = w * static_cast<size_t>(debug_screen->bpp);
  if (debug_screen->pitch < 0 ||
      static_cast<size_t>(debug_screen->pitch) < min_pitch) {
    return linapple_err_error;
  }
  debug_xrgb_buffer.resize(w * h);

  const VideoColor* pal = video_get_output_palette();
  if (pal == nullptr) {
    pal = debug_screen->palette.data();
  }
  for (size_t y = 0; y < h; ++y) {
    const uint8_t* src_row =
        debug_screen->pixels + static_cast<ptrdiff_t>(y) * debug_screen->pitch;
    uint32_t* dst_row = debug_xrgb_buffer.data() + (y * w);
    if (debug_screen->bpp == 1) {
      for (size_t x = 0; x < w; ++x) {
        const VideoColor& c = pal[src_row[x]];
        dst_row[x] = (static_cast<uint32_t>(c.r) << 16U) |
                     (static_cast<uint32_t>(c.g) << 8U) |
                     static_cast<uint32_t>(c.b);
      }
    } else {
      std::memcpy(dst_row, src_row, w * sizeof(uint32_t));
    }
  }
  ++debug_frame_seq;
  out->pixels = debug_xrgb_buffer.data();
  out->frame_seq = debug_frame_seq;
  out->width = debug_screen->w;
  out->height = debug_screen->h;
  out->pitch_bytes = static_cast<int32_t>(w * sizeof(uint32_t));
  out->reserved = 0;
  debug_frame_holder.store(std::this_thread::get_id());
  frame_lock.release();
  return linapple_ok;
}

auto linapple_debug_release_frame() -> LinappleStatus {
  if (debug_frame_holder.load() != std::this_thread::get_id()) {
    return linapple_err_invalid_argument;
  }
  debug_frame_holder.store(std::thread::id{});
  debug_frame_mutex.unlock();
  return linapple_ok;
}

auto linapple_debug_read_text_screen(LinappleDebugTextScreen* out) -> bool {
  if (out == nullptr) {
    return false;
  }
  const std::lock_guard<std::recursive_mutex> lock(video_draw_mutex);
  const VideoColor* pal = video_get_output_palette();
  for (size_t r = 0; r < linapple_debug_text_rows; ++r) {
    for (size_t c = 0; c < linapple_debug_text_cols; ++c) {
      out->cells[r][c] =
          static_cast<uint8_t>(debugger_virtual_text_screen[r][c]);
      out->fg_rgb[r][c] =
          resolve_debug_color(debugger_virtual_text_screen_fg[r][c], pal);
      out->bg_rgb[r][c] =
          resolve_debug_color(debugger_virtual_text_screen_bg[r][c], pal);
    }
  }
  return true;
}
