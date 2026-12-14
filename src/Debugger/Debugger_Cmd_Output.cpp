// SPDX-License-Identifier: GPL-2.0-only
#include "Debugger_Cmd_Output.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Debug.h"
#include "Debugger_Cmd_Config.h"
#include "Debugger_Console.h"
#include "Debugger_Help.h"
#include "Debugger_Parser.h"
#include "Debugger_Types.h"
#include "Util_MemoryTextFile.h"
#include "core/CoreState.h"
#include "core/LinAppleCore.h"
#include "core/Util_Text.h"

namespace {

// Types used by CmdOutputPrint and CmdOutputPrintf
enum PrintState : uint8_t {
  PS_LITERAL,
  PS_ESCAPE,
  PS_NEXT_ARG_BIN,
  PS_NEXT_ARG_HEX,
  PS_NEXT_ARG_DEC,
  PS_NEXT_ARG_CHR,
};

struct PrintFormat {
  int nValue;
  int eType;
};

}  // namespace

// Implementation

//===========================================================================
auto DebuggerRunScript(const char* pFileName) -> void {
  if (!pFileName || ((*pFileName) == 0)) {
    return;
  }

  MemoryTextFile script;
  std::string sFileName;

  if (*pFileName == '/') {
    sFileName = pFileName;
  } else {
    sFileName = system_state.program_dir.data();
    sFileName += '/';
    sFileName += pFileName;
  }

  if (console_input_ptr == nullptr) {
    ConsoleInputReset();
  }

  if (script.Read(sFileName)) {
    int nLine = script.GetNumLines();
    for (int iLine = 0; iLine < nLine; iLine++) {
      if (console_input_ptr == nullptr) {
        break;
      }
      script.GetLine(iLine, console_input_ptr, CONSOLE_WIDTH - 2);
      console_input_chars = static_cast<int>(strlen(console_input_ptr));
      DebuggerProcessCommand(false);
    }
  } else if (report_missing_scripts) {
    char sText[CONSOLE_WIDTH];
    ConsolePrintFormat(sText, "%sCouldn't load filename:", CHC_ERROR);
    ConsolePrintFormat(sText, "%s%s", CHC_STRING, sFileName.c_str());
  }
}

//===========================================================================
auto CmdOutputCalc(int nArgs) -> UpdateResult {
  if (nArgs == 0) {
    return Help_Arg_1(CMD_OUTPUT_CALC);
  }

  uint16_t address = args[1].nValue;
  char sText[CONSOLE_WIDTH];

  bool bHi = false;
  bool bLo = false;
  char c = FormatChar4Font(static_cast<uint8_t>(address), &bHi, &bLo);
  bool bParen = bHi || bLo;

  int nBit = 0;
  int nWidth = 8;
  address &= 0xFF;

  char sBin[16] = "";
  for (nBit = 0; nBit < nWidth; nBit++) {
    sBin[nWidth - 1 - nBit] = ((address & (1 << nBit)) != 0) ? '1' : '0';
  }

  snprintf(sText, sizeof(sText), "  $%02X = %3d = %%%s", address, address,
           sBin);

  if (bParen) {
    util_safe_strncat(sText, " (", sizeof(sText));
  }

  if (bParen) {
    int nLen = static_cast<int>(strlen(sText));
    sText[nLen] = c;
    sText[nLen + 1] = 0;
  }

  if (bHi) {
    util_safe_strncat(sText, "High", sizeof(sText));
  } else if (bLo) {
    util_safe_strncat(sText, "Ctrl", sizeof(sText));
  }

  if (bParen) {
    util_safe_strncat(sText, ")", sizeof(sText));
  }

  ConsoleBufferPush(sText);

  return ConsoleUpdate();
}

//===========================================================================
auto CmdOutputEcho(int nArgs) -> UpdateResult {
  (void)nArgs;
  if ((args[1].bType & TYPE_QUOTED_2) != 0) {
    ConsoleDisplayPush(args[1].sArg);
  } else {
    const char* text = console_first_arg;  // ConsoleInputPeek();
    if (text) {
      ConsoleDisplayPush(text);
    }
  }

  return ConsoleUpdate();
}

//===========================================================================
auto CmdOutputPrint(int nArgs) -> UpdateResult {
  // PRINT "A:",A," X:",X
  char sText[CONSOLE_WIDTH] = "";
  int nLen = 0;

  uint16_t nValue = 0;
  int iArg = 0;

  if (nArgs == 0) {
    return Help_Arg_1(CMD_OUTPUT_PRINT);
  }

  for (iArg = 1; iArg <= nArgs; iArg++) {
    if ((args[iArg].bType & TYPE_QUOTED_2) != 0) {
      nLen += StringCat(sText, args[iArg].sArg, CONSOLE_WIDTH);
      continue;
    }

    if (!ArgsGetValue(&args[iArg], &nValue)) {
      return Help_Arg_1(CMD_OUTPUT_PRINT);
    }

    nLen += snprintf(&sText[nLen], sizeof(sText) - nLen, "%d", nValue);
  }

  if (nLen != 0) {
    ConsoleBufferPush(sText);
  }

  return ConsoleUpdate();
}

//===========================================================================
auto CmdOutputPrintf(int nArgs) -> UpdateResult {
  // PRINTF "A:%d X:%d",A,X
  // PRINTF "Hex:%x  Dec:%d  Bin:%z",A,A,A

  char sText[CONSOLE_WIDTH] = "";

  std::vector<Arg> aValues;
  int iValue = 0;
  uint16_t nValue = 0;
  int nParamValues = 0;
  int nWidth = 0;
  int nLen = 0;
  PrintState eThis = PS_LITERAL;
  int iArg = 0;
  const char* pFormat = nullptr;

  if (nArgs < 1) {
    return Help_Arg_1(CMD_OUTPUT_PRINTF);
  }

  if ((args[1].bType & TYPE_QUOTED_2) == 0) {
    return Help_Arg_1(CMD_OUTPUT_PRINTF);
  }

  nParamValues = nArgs - 1;

  for (iArg = 2; iArg <= nArgs; iArg++) {
    aValues.push_back(args[iArg]);
  }

  pFormat = args[1].sArg;

  while ((*pFormat) != 0) {
    char c = *pFormat++;

    switch (eThis) {
      case PS_LITERAL:
        if (c == '%') {
          eThis = PS_ESCAPE;
        } else {
          sText[nLen++] = c;
        }
        break;

      case PS_ESCAPE:
        nWidth = 0;
        if ((c >= '0') && (c <= '9')) {
          nWidth = c - '0';
          c = *pFormat++;
        }

        switch (toupper(c)) {
          case 'X':
            eThis = PS_NEXT_ARG_HEX;
            break;
          case 'D':
            eThis = PS_NEXT_ARG_DEC;
            break;
          case 'Z':
            eThis = PS_NEXT_ARG_BIN;
            break;
          case 'C':
            eThis = PS_NEXT_ARG_CHR;
            break;
          default:
            sText[nLen++] = c;
            eThis = PS_LITERAL;
            break;
        }

        if (eThis != PS_LITERAL) {
          if (iValue >= nParamValues) {
            return Help_Arg_1(CMD_OUTPUT_PRINTF);
          }

          if (!ArgsGetValue(&aValues.at(iValue), &nValue)) {
            return Help_Arg_1(CMD_OUTPUT_PRINTF);
          }

          char sFormat[16];
          char sValue[CONSOLE_WIDTH];

          switch (eThis) {
            case PS_NEXT_ARG_HEX:
              if (nWidth != 0) {
                snprintf(sFormat, sizeof(sFormat), "%%0%dX", nWidth);
              } else {
                snprintf(sFormat, sizeof(sFormat), "%%X");
              }

              snprintf(sValue, sizeof(sValue), sFormat, nValue);
              break;

            case PS_NEXT_ARG_DEC:
              if (nWidth != 0) {
                snprintf(sFormat, sizeof(sFormat), "%%%dd", nWidth);
              } else {
                snprintf(sFormat, sizeof(sFormat), "%%d");
              }

              snprintf(sValue, sizeof(sValue), sFormat, nValue);
              break;

            case PS_NEXT_ARG_BIN: {
              int nBit = 0;
              if (nWidth == 0) {
                nWidth = 8;
              }

              for (nBit = 0; nBit < nWidth; nBit++) {
                sValue[nWidth - 1 - nBit] =
                    ((nValue & (1 << nBit)) != 0) ? '1' : '0';
              }
              sValue[nWidth] = 0;
            } break;

            case PS_NEXT_ARG_CHR:
              sValue[0] = static_cast<char>(nValue);
              sValue[1] = 0;
              break;

            default:
              break;
          }

          nLen += StringCat(sText, sValue, CONSOLE_WIDTH);

          iValue++;
          eThis = PS_LITERAL;
        }
        break;

      default:
        break;
    }

    if (nLen >= (CONSOLE_WIDTH - 1)) {
      break;
    }
  }

  if (nLen != 0) {
    ConsoleBufferPush(sText);
  }

  return ConsoleUpdate();
}

//===========================================================================
auto CmdOutputRun(int nArgs) -> UpdateResult {
  if (nArgs == 0) {
    return Help_Arg_1(CMD_OUTPUT_RUN);
  }

  if (nArgs != 1) {
    return Help_Arg_1(CMD_OUTPUT_RUN);
  }

  DebuggerRunScript(args[1].sArg);

  return ConsoleUpdate();
}
