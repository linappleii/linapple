# Frontend ABI Isolation & Structural Enforcement Plan

## Goal

Every frontend (SDL1, SDL2, SDL3, SDL3-ImGui, TUI, Headless, and future out-of-tree UIs) must talk to the emulator exclusively through a gated C99 Frontend ABI — never through direct access to `src/apple2/`, `src/Debugger/`, or non-ABI C++ internals under `src/core/`, and never through raw re-exports of internal functions.

## Part 1: Strip Existing Frontend Violations (Immediate)

Clean up every place where built-in frontends currently bypass the gated ABI or where ABI headers leak core internals:

1. **Remove core-internal plumbing from public ABI headers**
   - Move `frontend_forward_audio_channels`, `frontend_forward_audio_source_register`, and `frontend_forward_audio_source_unregister` out of `src/core/LinAppleCore_Audio.h` into `src/core/CoreState.h`.
   - Wrap `ProgramLoader` return codes and `BasicLiveSync` (`linapple_basic_sync_init` / `linapple_basic_sync_shutdown`) in the C99 ABI so `src/frontends/common/AppController.cpp` drops `#include "core/ProgramLoader.h"` and `#include "core/BasicLiveSync.h"`.

2. **Eliminate `core/Asset.h` from `src/frontends/`**
   - Wrap `asset_insert_master_disk()` behind a gated `linapple_*` ABI call.
   - Decouple frontend icon lifecycle (`sdl_asset_free_icon`) from `Asset.cpp` so frontends own their own window icons without registering callbacks into `core/Asset.h`.
   - Remove direct `assets->` global pointer access from SDL frontends.

3. **Eliminate `core/Log.h` from `src/frontends/`**
   - Stop frontends from calling C++ `Logger::*` directly. Frontends either log through their own frontend logger or through a gated C99 ABI logging entry point.

4. **Replace raw `peripheral_*` re-exports with gated `linapple_*` entry points**
   - Replace the re-exported `peripheral_command`, `peripheral_query`, `peripheral_command_by_id`, `peripheral_query_by_id`, and `peripheral_announce_audio_sources` in `LinAppleCore.h` / `LinAppleCore_Audio.h` and `linapple_core.map` with gated `linapple_peripheral_*` / `linapple_audio_*` calls that validate slots, IDs, and payloads at the perimeter.
   - Migrate direct slot-hardcoded `peripheral_command` / `peripheral_query` calls in `src/frontends/` (SDL1/2/3, ImGui, TUI, `HarddiskFrontend`, `MouseFrontend`, `StorageFrontend`, `ControlsFrontend`, `DiskSelect`, `JoystickFrontend`, `SuperSerialFrontend`) onto the gated ABI.

5. **Eliminate `core/Registry.h` (`Configuration` / `AppConfig`) from `src/frontends/`**
   - Migrate all 28 frontend files off `Configuration::instance()` and `config_load_*`/`config_save_*` onto `linapple_config_*` (`LinAppleCore_Config.h`) plus a frontend-owned CLI/UI config struct.
   - This eliminates the largest backdoor, which currently pulls `apple2/Apple2Types.h` and `apple2/CPU.h` transitively into every frontend translation unit.

6. **Separate shared pure utilities from core internals**
   - Audit `VideoSurface.h`, `VideoStretch.h`, `Util_Path.h`, `Util_Text.h`, and `Util_Endian.h` used by frontends and decide which move to `src/frontends/common/` vs a standalone zero-emulator-dependency utility layer.

## Part 2: Structural Compile-Time & Link-Time Enforcement (Deferred)

Once all frontends are violation-free, lock the boundary so any future leakage fails to compile or link:

1. **Dedicated boundary directory under `src/`:**
   - Move public C99 ABI headers (and shared peripheral value contracts such as `Peripheral_Types.h`, `Peripheral_Audio.h`, `Peripheral_Storage.h`, `Peripheral_Controls.h`) into `src/abi/linapple/`.
   - Frontends spell includes as `#include "linapple/..."` (matching future `/usr/include/linapple/` installs).
   - `src/apple2/peripherals/` includes shared contracts from `src/abi/linapple/` — inverting the dependency so the ABI never includes anything from `src/apple2/`.

2. **Compile-time include wall (CMake):**
   - `linapple_core` exposes `src/abi` as `PUBLIC` and `src` as `PRIVATE`.
   - Remove `src/`, `src/core/`, `src/apple2/`, and `src/Debugger/` from every frontend target's include path. Frontends see only `src/abi`, `src/frontends/common`, and `src/frontends/<fe>`.
   - Add a CI check compiling all headers in `src/abi/linapple/` with `-std=c99 -Wall -Wextra -Wpedantic -Werror -I src/abi` (without `-I src`) so ABI headers can never transitively pull in internal headers.

3. **Link-time symbol wall:**
   - Build `linapple_core` with `-fvisibility=hidden` and mark only declared `linapple_*` C99 ABI functions with `LINAPPLE_API` (`__attribute__((visibility("default")))`), enforced by `src/core/linapple_core.map`.
   - Link frontends against `linapple_core` (with shared-core linking verified in CI for all frontends) so any accidental `extern` reference to an internal symbol fails to link.
