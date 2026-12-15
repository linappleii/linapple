// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "linapple/LinAppleCore_Types.h"

namespace core {

// Validated Apple II slot number (0 = motherboard/internal, 1..7 = expansion).
struct SlotNumber {
  int value;

  static auto parse(int raw, SlotNumber* out) noexcept -> bool {
    if (out == nullptr || raw < 0 || raw > 7) {
      return false;
    }
    out->value = raw;
    return true;
  }

  static auto parse_expansion(int raw, SlotNumber* out) noexcept -> bool {
    if (out == nullptr || raw < 1 || raw > 7) {
      return false;
    }
    out->value = raw;
    return true;
  }
};

// Validated storage unit index within a controller's unit count.
struct StorageUnitIndex {
  uint8_t value;

  static auto parse(uint32_t raw, uint32_t unit_count,
                    StorageUnitIndex* out) noexcept -> bool {
    if (out == nullptr || raw >= unit_count || raw > 255U) {
      return false;
    }
    out->value = static_cast<uint8_t>(raw);
    return true;
  }
};

// Bounded caller-owned string output buffer that always NUL-terminates when
// capacity > 0 and never silently truncates.
struct BoundedOutBuf {
  char* data;
  size_t capacity;

  static auto from_c(LinappleStringBuf buf, BoundedOutBuf* out) noexcept
      -> bool {
    if (out == nullptr || (buf.capacity > 0 && buf.data == nullptr)) {
      return false;
    }
    out->data = buf.data;
    out->capacity = buf.capacity;
    return true;
  }

  auto write(const char* src, size_t* out_required = nullptr) const noexcept
      -> LinappleStatus {
    if (src == nullptr) {
      src = "";
    }
    const size_t len = std::strlen(src);
    const size_t required = len + 1;
    if (out_required != nullptr) {
      *out_required = required;
    }
    if (capacity == 0 || data == nullptr) {
      return linapple_err_buffer_too_small;
    }
    if (required > capacity) {
      data[0] = '\0';
      return linapple_err_buffer_too_small;
    }
    std::memcpy(data, src, required);
    return linapple_ok;
  }
};

// Validated read-only byte span parsed from a C99 LinappleByteSpan.
struct ValidatedByteSpan {
  const uint8_t* data;
  size_t length;

  static auto from_c(LinappleByteSpan span, size_t max_length,
                     ValidatedByteSpan* out) noexcept -> bool {
    if (out == nullptr || span.length > max_length ||
        (span.length > 0 && span.data == nullptr)) {
      return false;
    }
    out->data = span.data;
    out->length = span.length;
    return true;
  }
};

}  // namespace core
