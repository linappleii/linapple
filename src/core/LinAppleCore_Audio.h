// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI audio interface. */

#include <stddef.h>

#include "apple2/peripherals/Peripheral_Audio.h"

#ifdef __cplusplus
extern "C" {
#endif

void peripheral_announce_audio_sources(void);

#ifdef __cplusplus
/* The peripheral manager reports audio here and the core forwards it to the
   registered LinappleFrontendCallbacks. */
void frontend_forward_audio_channels(const char* peripheral_id, int slot,
                                     const float* const* channels,
                                     size_t num_channels, size_t num_samples);
void frontend_forward_audio_source_register(int slot, const char* peripheral_id,
                                            const PeripheralAudioInfo* info);
void frontend_forward_audio_source_unregister(int slot,
                                              const char* peripheral_id);
#endif

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
