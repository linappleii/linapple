// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI audio interface. */

#include <stddef.h>

#include "apple2/peripherals/Peripheral_Audio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*FrontendAudioChannelCallback)(const char* peripheral_id,
                                             int slot,
                                             const float* const* channels,
                                             size_t num_channels,
                                             size_t num_samples);
typedef void (*FrontendAudioSourceRegisterCallback)(
    int slot, const char* peripheral_id, const PeripheralAudioInfo* info);
typedef void (*FrontendAudioSourceUnregisterCallback)(int slot);

void linapple_set_audio_channel_callback(FrontendAudioChannelCallback cb);
void linapple_set_audio_source_register_callback(
    FrontendAudioSourceRegisterCallback cb);
void linapple_set_audio_source_unregister_callback(
    FrontendAudioSourceUnregisterCallback cb);
void peripheral_announce_audio_sources(void);

#ifdef __cplusplus
extern FrontendAudioChannelCallback frontend_audio_channel_cb;
extern FrontendAudioSourceRegisterCallback frontend_audio_register_cb;
extern FrontendAudioSourceUnregisterCallback frontend_audio_unregister_cb;
#endif

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
