// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <vector>

#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore_Config.h"
#include "core/LinAppleCore_Peripheral.h"

#ifdef __cplusplus
extern "C" {
#endif

auto peripheral_register_internal() -> void;
auto peripheral_plugins_init(const char* plugin_dir = nullptr) -> void;
auto peripheral_plugins_shutdown() -> void;
auto peripheral_find_internal(const char* name) -> Peripheral*;
auto peripheral_get_plugin_path(const char* name) -> const char*;
// The slot the Mouse in slot 4 key took over, with the descriptor names of the
// card it installed and of the card [Slots] would have put there ("" for none).
// False when the key overrode nothing. A save state written while the key had
// no reader names the displaced card, which is what lets such a file load.
auto peripheral_legacy_override(int* slot, const char** key_card,
                                const char** displaced) -> bool;

// A card a frontend wants for this run only, by descriptor id. The next
// peripheral_register_internal applies it after the slot table and the legacy
// keys and then forgets it: a card the configuration already placed satisfies
// the request where it is; otherwise the card goes into its default slot if
// that is empty, else the highest free slot below it, never displacing another
// card. Nothing is written to the configuration.
auto peripheral_request_card_for_run(const char* id) -> void;
// The slot holding the requested card after the last registration, or -1 when
// nothing was requested, no slot was free or the build has no such card.
auto peripheral_requested_slot() -> int;

#ifdef __cplusplus
}
#endif

// The built-in descriptors in the order they are walked: sorted by id.
auto peripheral_get_builtin_registry() -> std::vector<Peripheral*>&;
