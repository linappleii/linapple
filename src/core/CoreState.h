// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <cstdint>

#include "apple2/Apple2Types.h"  // IWYU pragma: export
#include "apple2/peripherals/Peripheral_Audio.h"
#include "core/LinAppleCore.h"
#include "core/Registry.h"

// The core's own run state. Frontends reach it through the ABI calls in
// LinAppleCore.h, never through these definitions.

constexpr uint32_t clks_per_frame_ntsc = 17030;
constexpr uint32_t clks_per_frame_pal = 20280;

struct SystemState {
  AppMode mode = app_mode_logo;
  uint32_t speed = emulation_speed_normal;
  std::array<char, path_max_len> program_dir{};
  bool video_scanner_ntsc = true;
  uint32_t clks_per_frame = clks_per_frame_ntsc;
  bool disable_debugger = false;
};

extern SystemState system_state;

constexpr const char* title_apple_2e_enhanced = "Enhanced Apple //e Emulator";

extern const char* app_title;
extern uint32_t emul_msec;
extern bool full_speed;
extern double current_clk_6502;

// Notifies the registered frontend callback (if linapple_frontend_cap_status is
// active) that status chrome or the debugger frame needs repainting.
auto core_notify_status_refresh(uint32_t reasons) -> void;

// The peripheral manager reports audio here and the core forwards it to the
// registered LinappleFrontendCallbacks.
extern "C" {
void peripheral_announce_audio_sources(void);
void frontend_forward_audio_channels(const char* peripheral_id, int slot,
                                     const float* const* channels,
                                     size_t num_channels, size_t num_samples);
void frontend_forward_audio_source_register(int slot, const char* peripheral_id,
                                            const PeripheralAudioInfo* info);
void frontend_forward_audio_source_unregister(int slot,
                                              const char* peripheral_id);
}
