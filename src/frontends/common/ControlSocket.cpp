// SPDX-License-Identifier: GPL-2.0-only
#include "common/ControlSocket.h"

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "common/FrontendLog.h"
#include "common/KeyboardTranslator.h"
#include "common/ScopedVideoFrame.h"
#include "common/StorageFrontend.h"
#include "linapple/LinAppleCore.h"

namespace {

constexpr size_t max_clients = 8;
constexpr size_t max_request_bytes = 65536;
constexpr size_t max_write_bytes = size_t{8} * size_t{1024} * size_t{1024};
constexpr size_t write_compact_threshold = 65536U;
constexpr size_t max_cmds_per_tick = 16U;
constexpr int max_wait_frames_limit = 3600;
constexpr int default_max_frames = 300;
constexpr int default_settle_frames = 10;
constexpr int max_settle_frames = 120;
constexpr int default_hold_frames = 3;
constexpr int max_hold_frames = 120;
constexpr int default_wait_frames = 60;
constexpr int type_hold_frames = 2;
constexpr int type_gap_frames = 2;
constexpr int mixed_graphics_height = 320;
constexpr int max_unit_id = 255;
constexpr uint32_t control_host_key_id = 0x7FFF0001U;
constexpr mode_t socket_file_mode = 0600;

constexpr size_t b64_in_group = 3U;
constexpr unsigned int b64_shift_0 = 18U;
constexpr unsigned int b64_shift_1 = 12U;
constexpr unsigned int b64_shift_2 = 6U;
constexpr uint32_t b64_mask = 0x3FU;
constexpr unsigned int hex_alpha_offset = 10U;
constexpr unsigned int utf8_2byte_prefix = 0xC0U;
constexpr unsigned int utf8_3byte_prefix = 0xE0U;
constexpr unsigned int utf8_cont_mask = 0x3FU;
constexpr unsigned int utf8_shift_6 = 6U;
constexpr unsigned int utf8_shift_12 = 12U;
constexpr size_t false_literal_len = 5U;
constexpr int decimal_base = 10;
constexpr uint64_t fnv_offset_basis = 14695981039346656037ULL;
constexpr size_t rgb_channels = 3U;
constexpr uint32_t byte_mask = 0xFFU;

constexpr uint8_t key_return = 0x0DU;
constexpr uint8_t key_escape = 0x1BU;
constexpr uint8_t key_tab = 0x09U;
constexpr uint8_t key_right = 0x15U;
constexpr uint8_t key_down = 0x0AU;
constexpr uint8_t key_up = 0x0BU;
constexpr uint8_t key_delete = 0x7FU;
constexpr uint8_t ascii_max = 0x7FU;
constexpr uint8_t ctrl_char_mask = 0x1FU;

struct ClientConn {
  int fd = -1;
  uint64_t id = 0;
  std::string read_buf;
  std::string write_buf;
  size_t write_offset = 0;
  bool dead = false;
};

struct KeyEvent {
  uint8_t apple_code = 0;
  bool has_key = false;
  bool shift = false;
  bool ctrl = false;
  bool open_apple = false;
  bool solid_apple = false;
  bool rept = false;
  int hold_frames = type_hold_frames;
  int gap_frames = type_gap_frames;
};

enum class ActivePhase : uint8_t {
  none = 0,
  typing_down,
  typing_gap,
  waiting_fixed,
  waiting_idle,
};

struct ActiveAction {
  ActivePhase phase = ActivePhase::none;
  uint64_t client_id = 0;
  std::vector<KeyEvent> keys;
  size_t key_index = 0;
  KeyEvent current_key{};
  int phase_frames_left = 0;
  bool wait_idle = false;
  int fixed_wait_frames = 0;
  int max_frames = default_max_frames;
  int settle_frames = default_settle_frames;
  int elapsed_wait_frames = 0;
  int stable_frames = 0;
  uint64_t last_hash = 0;
  bool has_last_hash = false;
  bool include_image = true;
  bool saved_turbo = false;
  bool turbo_suppressed = false;
};

struct ControlState {
  int listen_fd = -1;
  std::string socket_path;
  uint64_t next_client_id = 1;
  std::vector<ClientConn> clients;
  ActiveAction active;
};

ControlState state;

auto set_nonblocking(int fd) -> bool {
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

auto close_fd(int& fd) -> void {
  if (fd >= 0) {
    close(fd);
    fd = -1;
  }
}

auto find_client(uint64_t id) -> ClientConn* {
  for (auto& client : state.clients) {
    if (client.id == id) {
      return &client;
    }
  }
  return nullptr;
}

auto base64_encode(const uint8_t* data, size_t len) -> std::string {
  static constexpr char table[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2U) / b64_in_group) * 4U);
  size_t i = 0;
  while (i + b64_in_group <= len) {
    const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16U) |
                            (static_cast<uint32_t>(data[i + 1U]) << 8U) |
                            static_cast<uint32_t>(data[i + 2U]);
    out.push_back(table[(triple >> b64_shift_0) & b64_mask]);
    out.push_back(table[(triple >> b64_shift_1) & b64_mask]);
    out.push_back(table[(triple >> b64_shift_2) & b64_mask]);
    out.push_back(table[triple & b64_mask]);
    i += b64_in_group;
  }
  const size_t rem = len - i;
  if (rem == 1U) {
    const uint32_t triple = static_cast<uint32_t>(data[i]) << 16U;
    out.push_back(table[(triple >> b64_shift_0) & b64_mask]);
    out.push_back(table[(triple >> b64_shift_1) & b64_mask]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2U) {
    const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16U) |
                            (static_cast<uint32_t>(data[i + 1U]) << 8U);
    out.push_back(table[(triple >> b64_shift_0) & b64_mask]);
    out.push_back(table[(triple >> b64_shift_1) & b64_mask]);
    out.push_back(table[(triple >> b64_shift_2) & b64_mask]);
    out.push_back('=');
  }
  return out;
}

auto json_escape(const std::string& input) -> std::string {
  std::string out;
  out.reserve(input.size() + 8U);
  for (const unsigned char ch : input) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20U) {
          std::array<char, 8> buf{};
          std::snprintf(buf.data(), buf.size(), "\\u%04x", ch);
          out += buf.data();
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

auto make_error_json(const std::string& message) -> std::string {
  return R"({"ok":false,"error":")" + json_escape(message) + R"("})";
}

// Minimal, strict JSON value scanner for flat command objects.
auto skip_ws(const std::string& s, size_t pos) -> size_t {
  while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' ||
                            s[pos] == '\n')) {
    ++pos;
  }
  return pos;
}

auto decode_json_unicode_escape(const std::string& s, size_t& pos,
                                std::string& result) -> bool {
  if (pos + 4U > s.size()) {
    return false;
  }
  unsigned int code = 0;
  for (size_t k = 0; k < 4U; ++k) {
    const char h = s[pos++];
    code <<= 4U;
    if (h >= '0' && h <= '9') {
      code |= static_cast<unsigned int>(h - '0');
    } else if (h >= 'a' && h <= 'f') {
      code |= static_cast<unsigned int>(h - 'a') + hex_alpha_offset;
    } else if (h >= 'A' && h <= 'F') {
      code |= static_cast<unsigned int>(h - 'A') + hex_alpha_offset;
    } else {
      return false;
    }
  }
  if (code == 0U) {
    return false;
  }
  if (code < 0x80U) {
    result.push_back(static_cast<char>(code));
    return true;
  }
  if (code < 0x800U) {
    result.push_back(
        static_cast<char>(utf8_2byte_prefix | (code >> utf8_shift_6)));
    result.push_back(static_cast<char>(0x80U | (code & utf8_cont_mask)));
    return true;
  }
  result.push_back(
      static_cast<char>(utf8_3byte_prefix | (code >> utf8_shift_12)));
  result.push_back(
      static_cast<char>(0x80U | ((code >> utf8_shift_6) & utf8_cont_mask)));
  result.push_back(static_cast<char>(0x80U | (code & utf8_cont_mask)));
  return true;
}

auto parse_json_string(const std::string& s, size_t pos, std::string* out,
                       size_t* end_pos) -> bool {
  if (pos >= s.size() || s[pos] != '"') {
    return false;
  }
  ++pos;
  std::string result;
  while (pos < s.size()) {
    const char ch = s[pos++];
    if (ch == '"') {
      if (out != nullptr) {
        *out = result;
      }
      if (end_pos != nullptr) {
        *end_pos = pos;
      }
      return true;
    }
    if (ch != '\\') {
      result.push_back(ch);
      continue;
    }
    if (pos >= s.size()) {
      return false;
    }
    const char esc = s[pos++];
    if (esc == 'u') {
      if (!decode_json_unicode_escape(s, pos, result)) {
        return false;
      }
      continue;
    }
    switch (esc) {
      case '"':
        result.push_back('"');
        break;
      case '\\':
        result.push_back('\\');
        break;
      case '/':
        result.push_back('/');
        break;
      case 'b':
        result.push_back('\b');
        break;
      case 'f':
        result.push_back('\f');
        break;
      case 'n':
        result.push_back('\n');
        break;
      case 'r':
        result.push_back('\r');
        break;
      case 't':
        result.push_back('\t');
        break;
      default:
        return false;
    }
  }
  return false;
}

auto skip_json_value(const std::string& s, size_t pos, size_t* end_pos)
    -> bool {
  pos = skip_ws(s, pos);
  if (pos >= s.size()) {
    return false;
  }
  const char ch = s[pos];
  if (ch == '"') {
    return parse_json_string(s, pos, nullptr, end_pos);
  }
  if (ch == '{' || ch == '[') {
    const char open = ch;
    const char close = (ch == '{') ? '}' : ']';
    int depth = 0;
    while (pos < s.size()) {
      if (s[pos] == '"') {
        if (!parse_json_string(s, pos, nullptr, &pos)) {
          return false;
        }
        continue;
      }
      if (s[pos] == open) {
        ++depth;
      } else if (s[pos] == close) {
        --depth;
        if (depth == 0) {
          *end_pos = pos + 1U;
          return true;
        }
      }
      ++pos;
    }
    return false;
  }
  while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
         s[pos] != ' ' && s[pos] != '\t' && s[pos] != '\r' && s[pos] != '\n') {
    ++pos;
  }
  *end_pos = pos;
  return true;
}

auto find_json_field(const std::string& obj, const char* key,
                     size_t* value_start) -> bool {
  size_t pos = skip_ws(obj, 0);
  if (pos >= obj.size() || obj[pos] != '{') {
    return false;
  }
  ++pos;
  while (pos < obj.size()) {
    pos = skip_ws(obj, pos);
    if (pos >= obj.size() || obj[pos] == '}') {
      return false;
    }
    std::string field_name;
    if (!parse_json_string(obj, pos, &field_name, &pos)) {
      return false;
    }
    pos = skip_ws(obj, pos);
    if (pos >= obj.size() || obj[pos] != ':') {
      return false;
    }
    pos = skip_ws(obj, pos + 1U);
    if (field_name == key) {
      *value_start = pos;
      return true;
    }
    if (!skip_json_value(obj, pos, &pos)) {
      return false;
    }
    pos = skip_ws(obj, pos);
    if (pos >= obj.size() || obj[pos] != ',') {
      return false;
    }
    ++pos;
  }
  return false;
}

auto is_json_delim(char ch) -> bool {
  return ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' ||
         ch == '\r' || ch == '\n';
}

auto json_get_string(const std::string& obj, const char* key, std::string* out)
    -> bool {
  size_t pos = 0;
  if (!find_json_field(obj, key, &pos)) {
    return false;
  }
  return parse_json_string(obj, pos, out, nullptr);
}

auto json_get_bool(const std::string& obj, const char* key, bool* out) -> bool {
  size_t pos = 0;
  if (!find_json_field(obj, key, &pos)) {
    return false;
  }
  if (obj.compare(pos, 4U, "true") == 0 &&
      (pos + 4U == obj.size() || is_json_delim(obj[pos + 4U]))) {
    *out = true;
    return true;
  }
  if (obj.compare(pos, false_literal_len, "false") == 0 &&
      (pos + false_literal_len == obj.size() ||
       is_json_delim(obj[pos + false_literal_len]))) {
    *out = false;
    return true;
  }
  return false;
}

auto json_get_int(const std::string& obj, const char* key, int* out) -> bool {
  size_t pos = 0;
  if (!find_json_field(obj, key, &pos)) {
    return false;
  }
  if (pos >= obj.size()) {
    return false;
  }
  if (obj[pos] != '-' &&
      std::isdigit(static_cast<unsigned char>(obj[pos])) == 0) {
    return false;
  }
  errno = 0;
  char* end_ptr = nullptr;
  const auto val = std::strtol(obj.c_str() + pos, &end_ptr, decimal_base);
  if (errno == ERANGE || end_ptr == obj.c_str() + pos || val < INT_MIN ||
      val > INT_MAX) {
    return false;
  }
  if (*end_ptr != '\0' && !is_json_delim(*end_ptr)) {
    return false;
  }
  *out = static_cast<int>(val);
  return true;
}

auto json_get_string_array(const std::string& obj, const char* key,
                           std::vector<std::string>* out) -> bool {
  size_t pos = 0;
  if (!find_json_field(obj, key, &pos)) {
    return false;
  }
  if (pos >= obj.size() || obj[pos] != '[') {
    return false;
  }
  ++pos;
  out->clear();
  pos = skip_ws(obj, pos);
  if (pos < obj.size() && obj[pos] == ']') {
    return true;
  }
  while (pos < obj.size()) {
    pos = skip_ws(obj, pos);
    if (pos >= obj.size()) {
      return false;
    }
    std::string elem;
    if (!parse_json_string(obj, pos, &elem, &pos)) {
      return false;
    }
    out->push_back(elem);
    pos = skip_ws(obj, pos);
    if (pos >= obj.size()) {
      return false;
    }
    if (obj[pos] == ',') {
      ++pos;
      continue;
    }
    return obj[pos] == ']';
  }
  return false;
}

auto flush_client_writes(ClientConn& client) -> bool {
  while (client.write_offset < client.write_buf.size()) {
    const size_t remaining = client.write_buf.size() - client.write_offset;
    const ssize_t sent =
        send(client.fd, client.write_buf.data() + client.write_offset,
             remaining, MSG_NOSIGNAL);
    if (sent > 0) {
      client.write_offset += static_cast<size_t>(sent);
    } else if (sent < 0 && errno == EINTR) {
      continue;
    } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      break;
    } else {
      return false;
    }
  }
  if (client.write_offset >= client.write_buf.size()) {
    client.write_buf.clear();
    client.write_offset = 0;
  } else if (client.write_offset >= write_compact_threshold) {
    client.write_buf.erase(0, client.write_offset);
    client.write_offset = 0;
  }
  return true;
}

auto queue_response(uint64_t client_id, const std::string& json_line) -> void {
  ClientConn* client = find_client(client_id);
  if (client == nullptr || client->dead) {
    return;
  }
  const size_t pending = client->write_buf.size() - client->write_offset;
  if (pending + json_line.size() + 1U > max_write_bytes) {
    client->dead = true;
    return;
  }
  client->write_buf += json_line;
  client->write_buf.push_back('\n');
  if (!flush_client_writes(*client)) {
    client->dead = true;
  }
}

auto any_drive_busy() -> bool {
  const auto controllers = storage_frontend_list_controllers();
  for (const auto& ctrl : controllers) {
    for (uint32_t u = 0; u < ctrl.unit_count; ++u) {
      LinappleStorageUnitStatus status{};
      if (storage_frontend_query_unit(ctrl.slot, ctrl.peripheral_id.c_str(),
                                      static_cast<uint8_t>(u), &status) &&
          status.activity != linapple_storage_activity_idle) {
        return true;
      }
    }
  }
  return false;
}

auto video_mode_name(LinappleVideoMode mode) -> const char* {
  switch (mode) {
    case linapple_video_mono_custom:
      return "mono_custom";
    case linapple_video_color_standard:
      return "color_standard";
    case linapple_video_color_text_optimized:
      return "color_text_optimized";
    case linapple_video_color_tvemu:
      return "color_tvemu";
    case linapple_video_color_half_shift_dim:
      return "color_half_shift_dim";
    case linapple_video_mono_amber:
      return "mono_amber";
    case linapple_video_mono_green:
      return "mono_green";
    case linapple_video_mono_white:
      return "mono_white";
    default:
      return "unknown";
  }
}

auto screen_mode_name(const LinappleVideoSwitches& sw) -> const char* {
  if (sw.is_text != 0) {
    return (sw.is_80col != 0) ? "text80" : "text40";
  }
  const bool dhires = (sw.is_dhires != 0 && sw.is_80col != 0);
  if (sw.is_hires != 0) {
    if (dhires) {
      return (sw.is_mixed != 0) ? "dhires_mixed" : "dhires";
    }
    return (sw.is_mixed != 0) ? "hires_mixed" : "hires";
  }
  if (dhires) {
    return (sw.is_mixed != 0) ? "dlores_mixed" : "dlores";
  }
  return (sw.is_mixed != 0) ? "lores_mixed" : "lores";
}

auto fnv1a_update(uint64_t hash, const uint8_t* data, size_t len) -> uint64_t {
  constexpr uint64_t fnv_prime = 1099511628211ULL;
  for (size_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint64_t>(data[i]);
    hash *= fnv_prime;
  }
  return hash;
}

auto compute_screen_hash() -> uint64_t {
  uint64_t hash = fnv_offset_basis;
  LinappleVideoSwitches sw{};
  linapple_video_get_switches(&sw);
  hash = fnv1a_update(hash, reinterpret_cast<const uint8_t*>(&sw), sizeof(sw));

  LinappleTextScreen text{};
  if (linapple_video_read_text_screen(&text)) {
    const size_t start_row = (sw.is_text != 0) ? 0U : 20U;
    const size_t cols = (sw.is_80col != 0) ? 80U : 40U;
    if (sw.is_text != 0 || sw.is_mixed != 0) {
      for (size_t r = start_row; r < linapple_text_rows; ++r) {
        hash = fnv1a_update(hash, text.cells[r], cols);
      }
    }
  }

  if (sw.is_text == 0) {
    const ScopedVideoFrame frame(linapple_video_acquire_frame_without_overlay);
    if (frame.valid()) {
      const auto& view = frame.view();
      if (view.width > 0 && view.height > 0 &&
          view.pitch_bytes >= view.width * 4) {
        const int max_h = (sw.is_mixed != 0)
                              ? std::min(view.height, mixed_graphics_height)
                              : view.height;
        const auto* base = reinterpret_cast<const uint8_t*>(view.pixels);
        const size_t row_bytes = static_cast<size_t>(view.width) * 4U;
        for (int y = 0; y < max_h; ++y) {
          const auto* row = base + (static_cast<size_t>(y) *
                                    static_cast<size_t>(view.pitch_bytes));
          hash = fnv1a_update(hash, row, row_bytes);
        }
      }
    }
  }
  return hash;
}

auto build_screen_json(bool include_image) -> std::string {
  LinappleVideoSwitches sw{};
  linapple_video_get_switches(&sw);
  LinappleTextScreen text{};
  linapple_video_read_text_screen(&text);

  const AppMode app_mode = linapple_get_mode();
  const bool paused = (app_mode == app_mode_paused);
  const bool turbo = linapple_get_turbo();
  const bool drives_busy = any_drive_busy();

  std::string out = R"({"ok":true)";
  out += R"(,"mode":")";
  out += screen_mode_name(sw);
  out.push_back('"');
  out += R"(,"is_text":)";
  out += (sw.is_text != 0) ? "true" : "false";
  out += R"(,"is_mixed":)";
  out += (sw.is_mixed != 0) ? "true" : "false";
  out += R"(,"is_hires":)";
  out += (sw.is_hires != 0) ? "true" : "false";
  out += R"(,"is_dhires":)";
  out += (sw.is_dhires != 0) ? "true" : "false";
  out += R"(,"is_80col":)";
  out += (sw.is_80col != 0) ? "true" : "false";
  out += R"(,"is_page2":)";
  out += (sw.is_page2 != 0) ? "true" : "false";
  out += R"(,"alt_charset":)";
  out += (sw.alt_charset != 0) ? "true" : "false";
  out += R"(,"cursor_x":)" + std::to_string(text.cursor_x);
  out += R"(,"cursor_y":)" + std::to_string(text.cursor_y);
  out += R"(,"video_mode":")";
  out += video_mode_name(linapple_video_get_mode());
  out.push_back('"');
  out += R"(,"paused":)";
  out += paused ? "true" : "false";
  out += R"(,"turbo":)";
  out += turbo ? "true" : "false";
  out += R"(,"drives_busy":)";
  out += drives_busy ? "true" : "false";

  if (sw.is_text != 0 || sw.is_mixed != 0) {
    const auto* raw_cells = reinterpret_cast<const uint8_t*>(text.cells);
    out += R"(,"cells_b64":")";
    out += base64_encode(raw_cells, sizeof(text.cells));
    out.push_back('"');
  }

  if (include_image && sw.is_text == 0) {
    const ScopedVideoFrame frame(linapple_video_acquire_frame_without_overlay);
    if (frame.valid()) {
      const auto& view = frame.view();
      if (view.width > 0 && view.height > 0 &&
          view.pitch_bytes >= view.width * 4) {
        const int img_w = view.width;
        const int img_h = (sw.is_mixed != 0)
                              ? std::min(view.height, mixed_graphics_height)
                              : view.height;
        std::vector<uint8_t> rgb;
        rgb.reserve(static_cast<size_t>(img_w) * static_cast<size_t>(img_h) *
                    rgb_channels);
        const auto* base = reinterpret_cast<const uint8_t*>(view.pixels);
        for (int y = 0; y < img_h; ++y) {
          const auto* row = reinterpret_cast<const uint32_t*>(
              base +
              (static_cast<size_t>(y) * static_cast<size_t>(view.pitch_bytes)));
          for (int x = 0; x < img_w; ++x) {
            const uint32_t px = row[x];
            rgb.push_back(static_cast<uint8_t>((px >> 16U) & byte_mask));
            rgb.push_back(static_cast<uint8_t>((px >> 8U) & byte_mask));
            rgb.push_back(static_cast<uint8_t>(px & byte_mask));
          }
        }
        out += R"(,"image_width":)" + std::to_string(img_w);
        out += R"(,"image_height":)" + std::to_string(img_h);
        out += R"(,"pixels_rgb24_b64":")";
        out += base64_encode(rgb.data(), rgb.size());
        out.push_back('"');
      }
    }
  }

  out.push_back('}');
  return out;
}

auto build_drives_json() -> std::string {
  const auto controllers = storage_frontend_list_controllers();
  std::string out = R"({"ok":true,"drives":[)";
  bool first = true;
  for (const auto& ctrl : controllers) {
    for (uint32_t u = 0; u < ctrl.unit_count; ++u) {
      LinappleStorageUnitStatus status{};
      if (!storage_frontend_query_unit(ctrl.slot, ctrl.peripheral_id.c_str(),
                                       static_cast<uint8_t>(u), &status)) {
        continue;
      }
      if (!first) {
        out.push_back(',');
      }
      first = false;
      const char* activity = "idle";
      if (status.activity == linapple_storage_activity_read) {
        activity = "read";
      } else if (status.activity == linapple_storage_activity_write) {
        activity = "write";
      }
      out += R"({"slot":)" + std::to_string(ctrl.slot);
      out += R"(,"peripheral_id":")" + json_escape(ctrl.peripheral_id) + '"';
      out +=
          R"(,"controller_label":")" + json_escape(ctrl.controller_label) + '"';
      out += R"(,"unit":)" + std::to_string(u);
      out += R"(,"unit_label":")" + json_escape(status.unit_label) + '"';
      out += R"(,"loaded":)";
      out += (status.loaded != 0) ? "true" : "false";
      out += R"(,"write_protected":)";
      out += (status.write_protected != 0) ? "true" : "false";
      out += R"(,"activity":")";
      out += activity;
      out.push_back('"');
      out += R"(,"display_name":")" + json_escape(status.display_name) + '"';
      out += R"(,"path":")" + json_escape(status.full_path) + R"("})";
    }
  }
  out += "]}";
  return out;
}

auto apply_key_down(const KeyEvent& ev) -> void {
  if (ev.shift || ev.ctrl || ev.open_apple || ev.solid_apple) {
    linapple_set_modifiers(ev.shift, ev.ctrl, ev.open_apple, ev.solid_apple);
  }
  if (ev.rept) {
    linapple_set_rept(true);
  }
  if (ev.has_key) {
    linapple_set_key(control_host_key_id, ev.apple_code, true);
  }
}

auto apply_key_up(const KeyEvent& ev) -> void {
  if (ev.has_key) {
    linapple_set_key(control_host_key_id, ev.apple_code, false);
  }
  if (ev.rept) {
    linapple_set_rept(false);
  }
  if (ev.shift || ev.ctrl || ev.open_apple || ev.solid_apple) {
    linapple_set_modifiers(false, false, false, false);
  }
}

auto clear_active_action() -> void {
  if (state.active.phase == ActivePhase::typing_down) {
    apply_key_up(state.active.current_key);
  }
  if (state.active.turbo_suppressed) {
    linapple_set_turbo(state.active.saved_turbo);
  }
  state.active = ActiveAction{};
}

auto start_next_phase() -> void {
  if (state.active.key_index < state.active.keys.size()) {
    // Pause turbo while keys are held so large turbo frame bursts cannot trip
    // the Apple //e keyboard's hardware auto-repeat timer.
    if (!state.active.turbo_suppressed && linapple_get_turbo()) {
      state.active.saved_turbo = true;
      state.active.turbo_suppressed = true;
      linapple_set_turbo(false);
    }
    state.active.current_key = state.active.keys[state.active.key_index++];
    apply_key_down(state.active.current_key);
    state.active.phase = ActivePhase::typing_down;
    state.active.phase_frames_left =
        std::max(1, state.active.current_key.hold_frames);
    return;
  }
  if (state.active.turbo_suppressed) {
    linapple_set_turbo(state.active.saved_turbo);
    state.active.turbo_suppressed = false;
  }
  if (state.active.fixed_wait_frames > 0 && !state.active.wait_idle) {
    state.active.phase = ActivePhase::waiting_fixed;
    state.active.phase_frames_left = state.active.fixed_wait_frames;
    return;
  }
  if (state.active.wait_idle) {
    state.active.phase = ActivePhase::waiting_idle;
    state.active.elapsed_wait_frames = 0;
    state.active.stable_frames = 0;
    state.active.has_last_hash = false;
    return;
  }
  const uint64_t cid = state.active.client_id;
  const bool want_img = state.active.include_image;
  state.active = ActiveAction{};
  queue_response(cid, build_screen_json(want_img));
}

auto resolve_named_key(const std::string& name, uint8_t* out_code,
                       bool* out_is_reset) -> bool {
  *out_is_reset = false;
  std::string upper = name;
  for (char& ch : upper) {
    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  }

  if (upper == "RESET") {
    *out_is_reset = true;
    return true;
  }
  if (upper == "RETURN" || upper == "ENTER") {
    *out_code = key_return;
    return true;
  }
  if (upper == "ESC" || upper == "ESCAPE") {
    *out_code = key_escape;
    return true;
  }
  if (upper == "SPACE") {
    *out_code = 0x20U;
    return true;
  }
  if (upper == "TAB") {
    *out_code = key_tab;
    return true;
  }
  if (upper == "LEFT" || upper == "BACKSPACE") {
    *out_code = 0x08U;
    return true;
  }
  if (upper == "RIGHT") {
    *out_code = key_right;
    return true;
  }
  if (upper == "DOWN") {
    *out_code = key_down;
    return true;
  }
  if (upper == "UP") {
    *out_code = key_up;
    return true;
  }
  if (upper == "DELETE" || upper == "DEL") {
    *out_code = key_delete;
    return true;
  }
  if (name.size() == 1U) {
    const auto b = static_cast<unsigned char>(name[0]);
    if (b <= ascii_max) {
      *out_code = b;
      return true;
    }
    return false;
  }
  if (name.size() > 2U && name[0] == '0' &&
      (name[1] == 'x' || name[1] == 'X')) {
    bool all_hex = true;
    for (size_t i = 2U; i < name.size(); ++i) {
      if (std::isxdigit(static_cast<unsigned char>(name[i])) == 0) {
        all_hex = false;
        break;
      }
    }
    if (all_hex) {
      errno = 0;
      char* end_ptr = nullptr;
      const auto val = std::strtoul(name.c_str() + 2, &end_ptr, 16);
      if (errno != ERANGE && end_ptr != name.c_str() + 2 && *end_ptr == '\0' &&
          val <= ascii_max) {
        *out_code = static_cast<uint8_t>(val);
        return true;
      }
    }
  }
  return false;
}

auto clamp_frames(int val, int fallback) -> int {
  if (val <= 0) {
    return fallback;
  }
  return std::min(val, max_wait_frames_limit);
}

auto handle_type_text_cmd(uint64_t client_id, const std::string& line,
                          ActiveAction action) -> void {
  std::string text;
  if (!json_get_string(line, "text", &text)) {
    queue_response(client_id, make_error_json("type_text requires text"));
    return;
  }
  bool press_enter = true;
  json_get_bool(line, "press_enter", &press_enter);
  bool respect_caps = true;
  json_get_bool(line, "respect_caps_lock", &respect_caps);
  bool wait_idle = true;
  json_get_bool(line, "wait_idle", &wait_idle);
  action.wait_idle = wait_idle;

  const bool force_upper = respect_caps && (linapple_get_machine_type() <=
                                                linapple_machine_apple2_plus ||
                                            keyboard_get_caps());

  for (const unsigned char ch : text) {
    uint8_t code = ch;
    if (code == '\n') {
      code = key_return;
    } else if (force_upper && code >= 'a' && code <= 'z') {
      code = static_cast<uint8_t>(code - 'a' + 'A');
    }
    if (code <= ascii_max) {
      KeyEvent ev{};
      ev.has_key = true;
      ev.apple_code = code;
      ev.hold_frames = type_hold_frames;
      ev.gap_frames = type_gap_frames;
      action.keys.push_back(ev);
    }
  }
  if (press_enter) {
    KeyEvent ev{};
    ev.has_key = true;
    ev.apple_code = key_return;
    ev.hold_frames = type_hold_frames;
    ev.gap_frames = type_gap_frames;
    action.keys.push_back(ev);
  }
  state.active = std::move(action);
  start_next_phase();
}

auto parse_modifiers(const std::vector<std::string>& mods, KeyEvent& ev,
                     std::string* unknown_mod) -> bool {
  for (const auto& mod : mods) {
    std::string u = mod;
    for (char& ch : u) {
      ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    if (u == "SHIFT") {
      ev.shift = true;
    } else if (u == "CTRL" || u == "CONTROL") {
      ev.ctrl = true;
    } else if (u == "OPEN_APPLE" || u == "OPEN-APPLE") {
      ev.open_apple = true;
    } else if (u == "SOLID_APPLE" || u == "CLOSED_APPLE" ||
               u == "SOLID-APPLE" || u == "CLOSED-APPLE") {
      ev.solid_apple = true;
    } else if (u == "REPT" || u == "REPEAT") {
      ev.rept = true;
    } else {
      *unknown_mod = mod;
      return false;
    }
  }
  return true;
}

auto handle_press_key_cmd(uint64_t client_id, const std::string& line,
                          ActiveAction action) -> void {
  std::string key_name;
  const bool has_key_name =
      json_get_string(line, "key", &key_name) && !key_name.empty();
  int raw_code = -1;
  const bool has_raw_code = json_get_int(line, "code", &raw_code) &&
                            raw_code >= 0 && raw_code <= ascii_max;

  std::vector<std::string> mods;
  json_get_string_array(line, "modifiers", &mods);

  KeyEvent ev{};
  std::string unknown_mod;
  if (!parse_modifiers(mods, ev, &unknown_mod)) {
    queue_response(client_id,
                   make_error_json("unknown modifier: " + unknown_mod));
    return;
  }

  int hold = default_hold_frames;
  json_get_int(line, "hold_frames", &hold);
  ev.hold_frames = std::max(1, std::min(hold, max_hold_frames));
  ev.gap_frames = type_gap_frames;

  bool wait_idle = true;
  json_get_bool(line, "wait_idle", &wait_idle);
  action.wait_idle = wait_idle;

  bool is_reset = false;
  if (has_raw_code) {
    ev.has_key = true;
    ev.apple_code = static_cast<uint8_t>(raw_code);
  } else if (has_key_name) {
    uint8_t code = 0;
    if (!resolve_named_key(key_name, &code, &is_reset)) {
      queue_response(client_id, make_error_json("unknown key: " + key_name));
      return;
    }
    if (!is_reset) {
      ev.has_key = true;
      ev.apple_code = code;
    }
  } else if (!ev.open_apple && !ev.solid_apple) {
    queue_response(client_id,
                   make_error_json("press_key requires key, code, or "
                                   "OPEN_APPLE/SOLID_APPLE modifier"));
    return;
  }

  if (is_reset) {
    if (ev.open_apple && ev.ctrl) {
      linapple_reset_hard();
    } else {
      linapple_reset_soft();
    }
    state.active = std::move(action);
    start_next_phase();
    return;
  }

  if (ev.has_key && ev.ctrl) {
    const uint8_t c = ev.apple_code;
    if (c >= 'a' && c <= 'z') {
      ev.apple_code = static_cast<uint8_t>(c - 'a' + 1U);
    } else if (c >= '@' && c <= '_') {
      ev.apple_code = static_cast<uint8_t>(c & ctrl_char_mask);
    }
  }

  action.keys.push_back(ev);
  state.active = std::move(action);
  start_next_phase();
}

auto handle_async_action_cmd(uint64_t client_id, const std::string& cmd,
                             const std::string& line) -> void {
  if (state.active.phase != ActivePhase::none) {
    queue_response(
        client_id,
        make_error_json("busy: another input or wait action is in progress"));
    return;
  }
  if (linapple_get_mode() == app_mode_paused) {
    queue_response(
        client_id,
        make_error_json("emulator is paused; resume execution first"));
    return;
  }

  ActiveAction action{};
  action.client_id = client_id;
  action.include_image = true;
  json_get_bool(line, "include_image", &action.include_image);
  int max_frames = default_max_frames;
  json_get_int(line, "max_frames", &max_frames);
  action.max_frames = clamp_frames(max_frames, default_max_frames);
  int settle_frames = default_settle_frames;
  json_get_int(line, "settle_frames", &settle_frames);
  action.settle_frames =
      std::max(1, std::min(settle_frames, max_settle_frames));

  if (cmd == "type_text") {
    handle_type_text_cmd(client_id, line, std::move(action));
    return;
  }
  if (cmd == "press_key") {
    handle_press_key_cmd(client_id, line, std::move(action));
    return;
  }

  // cmd == "wait"
  int frames = default_wait_frames;
  json_get_int(line, "frames", &frames);
  bool until_idle = true;
  json_get_bool(line, "until_idle", &until_idle);
  action.wait_idle = until_idle;
  action.fixed_wait_frames = clamp_frames(frames, default_wait_frames);
  state.active = std::move(action);
  start_next_phase();
}

auto handle_command(uint64_t client_id, const std::string& line) -> void {
  std::string cmd;
  if (!json_get_string(line, "cmd", &cmd)) {
    queue_response(client_id, make_error_json("missing or invalid cmd"));
    return;
  }

  if (cmd == "ping") {
    std::string out = R"({"ok":true,"paused":)";
    out += (linapple_get_mode() == app_mode_paused) ? "true" : "false";
    out += R"(,"turbo":)";
    out += linapple_get_turbo() ? "true" : "false";
    out += R"(,"machine_type":)" +
           std::to_string(static_cast<int>(linapple_get_machine_type()));
    out.push_back('}');
    queue_response(client_id, out);
    return;
  }

  if (cmd == "get_screen") {
    bool include_image = true;
    json_get_bool(line, "include_image", &include_image);
    queue_response(client_id, build_screen_json(include_image));
    return;
  }

  if (cmd == "list_drives") {
    queue_response(client_id, build_drives_json());
    return;
  }

  if (cmd == "set_execution") {
    bool paused = false;
    if (json_get_bool(line, "paused", &paused)) {
      const AppMode target = paused ? app_mode_paused : app_mode_running;
      linapple_set_mode(static_cast<int32_t>(target));
    }
    bool turbo = false;
    if (json_get_bool(line, "turbo", &turbo)) {
      if (state.active.turbo_suppressed) {
        state.active.saved_turbo = turbo;
      } else {
        linapple_set_turbo(turbo);
      }
    }
    const bool effective_turbo = state.active.turbo_suppressed
                                     ? state.active.saved_turbo
                                     : linapple_get_turbo();
    std::string out = R"({"ok":true,"paused":)";
    out += (linapple_get_mode() == app_mode_paused) ? "true" : "false";
    out += R"(,"turbo":)";
    out += effective_turbo ? "true" : "false";
    out.push_back('}');
    queue_response(client_id, out);
    return;
  }

  if (cmd == "reset") {
    bool hard = false;
    json_get_bool(line, "hard", &hard);
    if (hard) {
      linapple_reset_hard();
    } else {
      linapple_reset_soft();
    }
    queue_response(client_id, "{\"ok\":true}");
    return;
  }

  if (cmd == "mount_disk") {
    int slot = storage_frontend_disk_slot();
    json_get_int(line, "slot", &slot);
    std::string peripheral_id = storage_disk_ii_id;
    json_get_string(line, "peripheral_id", &peripheral_id);
    int unit = 0;
    json_get_int(line, "unit", &unit);
    std::string path;
    if (!json_get_string(line, "path", &path) || path.empty()) {
      queue_response(client_id, make_error_json("mount_disk requires path"));
      return;
    }
    bool write_protected = false;
    json_get_bool(line, "write_protected", &write_protected);
    if (unit < 0 || unit > max_unit_id) {
      queue_response(client_id, make_error_json("invalid unit"));
      return;
    }
    const LinappleStorageError err = storage_frontend_mount(
        slot, peripheral_id.c_str(), static_cast<uint8_t>(unit), path.c_str(),
        write_protected);
    if (err != linapple_storage_err_none) {
      const char* msg =
          linapple_storage_error_message(static_cast<int32_t>(err));
      queue_response(client_id,
                     make_error_json(msg != nullptr ? msg : "mount failed"));
      return;
    }
    queue_response(client_id, "{\"ok\":true}");
    return;
  }

  if (cmd == "eject_disk") {
    int slot = storage_frontend_disk_slot();
    json_get_int(line, "slot", &slot);
    std::string peripheral_id = storage_disk_ii_id;
    json_get_string(line, "peripheral_id", &peripheral_id);
    int unit = 0;
    json_get_int(line, "unit", &unit);
    if (unit < 0 || unit > max_unit_id) {
      queue_response(client_id, make_error_json("invalid unit"));
      return;
    }
    const LinappleStorageError err = storage_frontend_eject(
        slot, peripheral_id.c_str(), static_cast<uint8_t>(unit));
    if (err != linapple_storage_err_none) {
      const char* msg =
          linapple_storage_error_message(static_cast<int32_t>(err));
      queue_response(client_id,
                     make_error_json(msg != nullptr ? msg : "eject failed"));
      return;
    }
    queue_response(client_id, "{\"ok\":true}");
    return;
  }

  if (cmd == "save_state") {
    std::string path;
    if (!json_get_string(line, "path", &path) || path.empty()) {
      queue_response(client_id, make_error_json("save_state requires path"));
      return;
    }
    const LinappleStatus st = linapple_snapshot_save_file(path.c_str());
    if (st != linapple_ok) {
      queue_response(client_id, make_error_json("failed to save state"));
      return;
    }
    queue_response(client_id, "{\"ok\":true}");
    return;
  }

  if (cmd == "load_state") {
    std::string path;
    if (!json_get_string(line, "path", &path) || path.empty()) {
      queue_response(client_id, make_error_json("load_state requires path"));
      return;
    }
    const LinappleStatus st = linapple_snapshot_load_file(path.c_str());
    if (st != linapple_ok) {
      queue_response(client_id, make_error_json("failed to load state"));
      return;
    }
    queue_response(client_id, "{\"ok\":true}");
    return;
  }

  if (cmd == "type_text" || cmd == "press_key" || cmd == "wait") {
    handle_async_action_cmd(client_id, cmd, line);
    return;
  }

  queue_response(client_id, make_error_json("unknown cmd: " + cmd));
}

auto accept_new_clients() -> void {
  if (state.listen_fd < 0) {
    return;
  }
  while (state.clients.size() < max_clients) {
    const int client_fd = accept(state.listen_fd, nullptr, nullptr);
    if (client_fd < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    if (fcntl(client_fd, F_SETFD, FD_CLOEXEC) != 0 ||
        !set_nonblocking(client_fd)) {
      close(client_fd);
      continue;
    }
    ClientConn conn{};
    conn.fd = client_fd;
    conn.id = state.next_client_id++;
    state.clients.push_back(std::move(conn));
  }
}

auto poll_clients() -> void {
  std::array<char, 4096> buf{};
  for (size_t i = 0; i < state.clients.size();) {
    auto& client = state.clients[i];
    bool alive = !client.dead;

    while (alive) {
      const ssize_t n = recv(client.fd, buf.data(), buf.size(), 0);
      if (n > 0) {
        if (client.read_buf.size() + static_cast<size_t>(n) >
            max_request_bytes) {
          queue_response(client.id, make_error_json("request too large"));
          alive = false;
          break;
        }
        client.read_buf.append(buf.data(), static_cast<size_t>(n));
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;
      } else {
        alive = false;
        break;
      }
    }

    size_t nl = std::string::npos;
    size_t cmds_this_tick = 0;
    while (alive && !client.dead && cmds_this_tick < max_cmds_per_tick &&
           (nl = client.read_buf.find('\n')) != std::string::npos) {
      std::string line = client.read_buf.substr(0, nl);
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      client.read_buf.erase(0, nl + 1U);
      if (!line.empty()) {
        const uint64_t cid = client.id;
        handle_command(cid, line);
        ++cmds_this_tick;
      }
    }

    if (client.dead) {
      alive = false;
    }
    if (alive && !flush_client_writes(client)) {
      alive = false;
    }

    if (!alive) {
      if (state.active.client_id == client.id) {
        clear_active_action();
      }
      close_fd(client.fd);
      state.clients.erase(state.clients.begin() + static_cast<ptrdiff_t>(i));
    } else {
      ++i;
    }
  }
}

auto step_active_action() -> void {
  if (state.active.phase == ActivePhase::none) {
    return;
  }
  if (linapple_get_mode() == app_mode_paused) {
    return;
  }
  if (find_client(state.active.client_id) == nullptr) {
    clear_active_action();
    return;
  }

  switch (state.active.phase) {
    case ActivePhase::typing_down:
      --state.active.phase_frames_left;
      if (state.active.phase_frames_left <= 0) {
        apply_key_up(state.active.current_key);
        if (state.active.current_key.gap_frames > 0) {
          state.active.phase = ActivePhase::typing_gap;
          state.active.phase_frames_left = state.active.current_key.gap_frames;
        } else {
          start_next_phase();
        }
      }
      break;

    case ActivePhase::typing_gap:
      --state.active.phase_frames_left;
      if (state.active.phase_frames_left <= 0) {
        start_next_phase();
      }
      break;

    case ActivePhase::waiting_fixed:
      --state.active.phase_frames_left;
      if (state.active.phase_frames_left <= 0) {
        const uint64_t cid = state.active.client_id;
        const bool want_img = state.active.include_image;
        state.active = ActiveAction{};
        queue_response(cid, build_screen_json(want_img));
      }
      break;

    case ActivePhase::waiting_idle: {
      ++state.active.elapsed_wait_frames;
      const bool busy = any_drive_busy();
      const uint64_t hash = compute_screen_hash();
      if (!busy && state.active.has_last_hash &&
          hash == state.active.last_hash) {
        ++state.active.stable_frames;
      } else {
        state.active.stable_frames = 0;
      }
      state.active.last_hash = hash;
      state.active.has_last_hash = true;

      if (state.active.stable_frames >= state.active.settle_frames ||
          state.active.elapsed_wait_frames >= state.active.max_frames) {
        const uint64_t cid = state.active.client_id;
        const bool want_img = state.active.include_image;
        state.active = ActiveAction{};
        queue_response(cid, build_screen_json(want_img));
      }
      break;
    }

    case ActivePhase::none:
      break;
  }
}

}  // namespace

auto control_socket_init(const char* path) -> bool {
  control_socket_shutdown();
  if (path == nullptr || path[0] == '\0') {
    return false;
  }

  sockaddr_un addr{};
  const size_t path_len = std::strlen(path);
  if (path_len >= sizeof(addr.sun_path)) {
    frontend_log::error("Control socket path too long: %s", path);
    return false;
  }

  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, path, path_len + 1U);

  struct stat st{};
  if (lstat(path, &st) == 0) {
    if (!S_ISSOCK(st.st_mode)) {
      frontend_log::error("Control socket path exists and is not a socket: %s",
                          path);
      return false;
    }
    const int probe_fd =
        socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (probe_fd >= 0) {
      const int rc = connect(probe_fd, reinterpret_cast<const sockaddr*>(&addr),
                             sizeof(addr));
      const int conn_err = errno;
      close(probe_fd);
      if (rc == 0 || conn_err == EINPROGRESS || conn_err == EAGAIN) {
        frontend_log::error("Control socket is already in use: %s", path);
        return false;
      }
    }
    if (unlink(path) != 0 && errno != ENOENT) {
      frontend_log::error("Failed to remove stale control socket %s: %s", path,
                          std::strerror(errno));
      return false;
    }
  }

  const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    frontend_log::error("Failed to create control socket: %s",
                        std::strerror(errno));
    return false;
  }

  if (!set_nonblocking(fd)) {
    close(fd);
    return false;
  }

  const mode_t old_umask = umask(0077);
  const int bind_rc =
      bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
  const int bind_err = errno;
  umask(old_umask);
  if (bind_rc != 0) {
    frontend_log::error("Failed to bind control socket %s: %s", path,
                        std::strerror(bind_err));
    close(fd);
    return false;
  }

  if (chmod(path, socket_file_mode) != 0) {
    frontend_log::error("Failed to set permissions on control socket %s: %s",
                        path, std::strerror(errno));
    close(fd);
    unlink(path);
    return false;
  }

  if (listen(fd, static_cast<int>(max_clients)) != 0) {
    frontend_log::error("Failed to listen on control socket %s: %s", path,
                        std::strerror(errno));
    close(fd);
    unlink(path);
    return false;
  }

  state.listen_fd = fd;
  state.socket_path = path;
  return true;
}

auto control_socket_shutdown() -> void {
  clear_active_action();
  for (auto& client : state.clients) {
    close_fd(client.fd);
  }
  state.clients.clear();
  close_fd(state.listen_fd);
  if (!state.socket_path.empty()) {
    unlink(state.socket_path.c_str());
    state.socket_path.clear();
  }
}

auto control_socket_is_active() -> bool { return state.listen_fd >= 0; }

auto control_socket_tick() -> void {
  if (state.listen_fd < 0) {
    return;
  }
  accept_new_clients();
  poll_clients();
  step_active_action();
}
