// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI audio interface. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  linapple_audio_name_max = 16,
  linapple_audio_max_channels = 16,
};

/* Enumerators start at 1 so that a zeroed LinappleAudioInfo is invalid rather
   than silently meaning one of the two forms. */
typedef enum {
  linapple_audio_cpu_clocked = 1,
  linapple_audio_absolute = 2,
} LinappleAudioTimeBase;

typedef struct LinappleAudioChannelInfo {
  char name[linapple_audio_name_max];
  float default_pan_left;
  float default_pan_right;
} LinappleAudioChannelInfo;

typedef struct LinappleAudioInfo {
  uint32_t time_base; /* LinappleAudioTimeBase */
  uint32_t cycle_divisor;
  uint32_t sample_rate;
  uint32_t num_channels;
  float peak_magnitude;
  LinappleAudioChannelInfo channels[linapple_audio_max_channels];
} LinappleAudioInfo;

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
