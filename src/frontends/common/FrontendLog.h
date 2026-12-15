// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "linapple/LinAppleCore.h"

namespace frontend_log {

constexpr size_t message_buffer_size = 1024;

inline auto write_v(int32_t level, const char* format, va_list args) -> void {
  if (format == nullptr) {
    return;
  }
  std::array<char, message_buffer_size> buf{};
  const int written = std::vsnprintf(buf.data(), buf.size(), format, args);
  if (written < 0) {
    return;
  }
  (void)linapple_log_write(level, buf.data());
}

[[gnu::format(printf, 1, 2)]] inline auto error(const char* format, ...)
    -> void {
  va_list args;
  va_start(args, format);
  write_v(linapple_log_error, format, args);
  va_end(args);
}

[[gnu::format(printf, 1, 2)]] inline auto warning(const char* format, ...)
    -> void {
  va_list args;
  va_start(args, format);
  write_v(linapple_log_warning, format, args);
  va_end(args);
}

[[gnu::format(printf, 1, 2)]] inline auto info(const char* format, ...)
    -> void {
  va_list args;
  va_start(args, format);
  write_v(linapple_log_info, format, args);
  va_end(args);
}

}  // namespace frontend_log
