// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* NOLINTBEGIN(modernize-use-trailing-return-type, modernize-use-using) */
/* Justification: pure C99 Frontend ABI input interface. */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A seven-bit code under a strobe, as the motherboard sees it; host_key pairs
   a release with its press whatever the modifiers did in between. */
void linapple_set_key(uint32_t host_key, uint8_t apple_code, bool down);
void linapple_set_key_state(uint8_t apple_code, bool down);

/* The REPT key of a II or II Plus keyboard; a //e has none. */
void linapple_set_rept(bool down);

/* Every key and switch the host held is let go, as on focus loss. */
void linapple_set_key_release_all(void);

void linapple_set_modifiers(bool shift, bool ctrl, bool open_apple,
                            bool solid_apple);
void linapple_get_modifiers(bool* shift, bool* ctrl, bool* open_apple,
                            bool* solid_apple);

/* The rocker switch selects the local half of the keyboard ROM and of the
   character generator (Apple IIe Technical Reference Manual, p. 10), so
   keyboard translation and video share it. */
void linapple_set_rocker_switch(bool local);
bool linapple_get_rocker_switch(void);

/* The game connector's side of the switch inputs: a button on PB0-PB2, the
   lines a plug's resistors pull down and the //e's shift-key mod jumper. The
   keyboard's side is linapple_set_modifiers. */
void linapple_set_game_switch(uint8_t line, bool down);
void linapple_set_game_pulldowns(uint8_t mask);
void linapple_set_shift_key_mod(bool jumper_in);

#ifdef __cplusplus
}
#endif

/* NOLINTEND(modernize-use-trailing-return-type, modernize-use-using) */
