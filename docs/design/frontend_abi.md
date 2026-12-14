# LinApple C99 Frontend ABI

This document specifies the C99 Frontend ABI between Tier 2 (Frontends / UIs)
and Tier 3/4 (Core Bridge, Hardware Emulation, Peripherals, and Integrated
Debugger).

## Design Guarantees

1. **Strict C99 Compliance:** Every public header under
   `src/core/LinAppleCore*.h` and every peripheral interface/command header
   (`Peripheral_Types.h`, `Peripheral_Audio.h`, `Peripheral_Storage.h`,
   `Peripheral_Controls.h`, `*Commands.h`, `*Error.h`) compiles cleanly with
   `-std=c99 -Wall -Wextra -Wpedantic -Werror`.
2. **Versioning & Capability Agreement:** `linapple_abi_version()` returns
   `linapple_frontend_abi_version`. Callback descriptors
   (`LinappleFrontendCallbacks`) validate `abi_version`, `struct_size`, and
   exact agreement between capability bits and non-NULL callback pointers.
   A descriptor from an older header is read only up to its `struct_size`,
   which must end on a member, and the members past it count as NULL.
   `linapple_register_frontend_callbacks` is the only way to receive video,
   audio, title and log callbacks. Registering replaces the previous
   descriptor, and registering or clearing returns only once none of the
   previous descriptor's callbacks is running. `on_audio_source_unregister`
   is called once for each source `on_audio_source_register` announced, with
   that source's slot and `peripheral_id`, never with NULL.
3. **Memory Safety & Immutability ("Parse at the Perimeter"):**
   - All string outputs take a caller-owned
     `LinappleStringBuf { char* data; size_t capacity; }`, always NUL-terminate
     when `capacity > 0`, and return `linapple_err_buffer_too_small` with the
     required length instead of silently truncating.
   - Framebuffers (`LinappleFrameView`) expose `const uint32_t* pixels` under
     internal `acquire`/`release` locking (`linapple_video_acquire_frame` /
     `linapple_video_release_frame`).
     `linapple_video_acquire_frame_without_overlay` gives the same frame
     without the drive LED panel, for backgrounds a frontend draws its own UI
     over, under the same lock and the same release.
   - The frame lock is not recursive: an acquire by the thread already holding
     the frame returns `linapple_err_busy`, and a release by a thread that holds
     nothing returns `linapple_err_invalid_argument`. The debugger frame
     (`linapple_debug_acquire_frame` / `linapple_debug_release_frame`) is a
     private copy under a lock of its own, so holding it never blocks the video
     frame.
   - `on_video_frame` runs with the video frame lock held. `frame_seq`
     advances by one for each refresh that writes new pixels, and only then.
   - No entry point takes an enum by value. Setters such as
     `linapple_set_mode` take the enum's value as `int32_t` and refuse one
     outside it, which an enum parameter would make undefined behaviour. Each
     ABI enum that restates an internal one is checked against it at compile
     time.
   - The ABI headers declare only C ABI: no internal state or C++ entry
     point. A frontend reads and sets mode, speed, turbo and the video
     standard through calls. `linapple_video_set_standard` also sets the 6502
     clock (`linapple_get_clock_hz`) and the cycles in one frame
     (`linapple_video_get_cycles_per_frame`), which a frontend paces frames
     by. `linapple_is_full_speed` reports whether the last frame ran at full
     speed.
   - `linapple_set_mode` refuses `app_mode_debug` and `app_mode_stepping`, so
     the core never sits in a debugger mode with no debugger entered. Only
     `linapple_debug_enter` reaches them.
   - The host time source may be set from any thread while cards read it.
     `linapple_time_set_source` refuses a fixed time or an offset whose local
     time falls outside years 0 to 65535 or outside the host's `time_t`, and
     keeps the previous source.
   - `linapple_snapshot_save_file` writes a uniquely named file beside the
     target, `fsync`s it and renames it over the target, so a crash leaves the
     old save or the new one and never touches a file of the caller's own.
   - All inputs are validated at ABI entry points before entering core
     internals.
4. **Multi-Slot & Slot 0 Addressing:** Expansion slots (`1..7`) may hold
   multiple instances of the same card (e.g., two Mockingboards in Slots 4 & 5,
   two Disk II cards in Slots 5 & 6), and Slot 0 holds multiple internal devices
   concurrently (`Keyboard`, `Speaker`, `Joystick`). Frontends discover active
   devices via `linapple_peripheral_active_count()` /
   `linapple_peripheral_get_active()` and address cards by
   `(slot, peripheral_id)` via `peripheral_command_by_id` /
   `peripheral_query_by_id`.
5. **Command Results:** `peripheral_command_by_id` only queues a command.
   `linapple_peripheral_command_sync` runs the queue and then the command on
   the calling thread and hands back the card's own return value. For the
   generic storage commands (`Peripheral_Storage.h`) that value is a
   `StorageError`, and for the generic controls command
   (`Peripheral_Controls.h`) a `ControlsError`, not a `PeripheralStatus`. The
   `frontends/common` storage and controls wrappers check nothing a card
   checks and return the card's error.
6. **Build Boundary:** The core compiles no frontend source and includes no
   `frontends/` header, and the shared core links with `-Wl,--no-undefined`.
   Frontend sources build without `src/apple2` and `src/Debugger` on their
   include path, so they reach the emulator only through `src/core/` and the
   peripheral headers listed above.

## Header Map

| Header | Domain |
| :--- | :--- |
| `src/core/LinAppleCore.h` | Umbrella header, ABI version, lifecycle, frame execution, reset, machine/language/speed/turbo, callback registration |
| `src/core/LinAppleCore_Types.h` | `LinappleStatus`, `AppMode`, `LinappleMachineType`, `LinappleLanguage`, `LinAppleKey`, `LinappleByteSpan`, `LinappleStringBuf`, `LinappleFrameView`, `LinappleFrontendCallbacks` |
| `src/core/LinAppleCore_Video.h` | Video dimensions, monitor modes, NTSC/PAL and cycles per frame, budget mode, LEDs, locked framebuffer view, TUI text-screen snapshot (`LinappleTextScreen`) |
| `src/core/LinAppleCore_Audio.h` | Planar float PCM audio callbacks & source discovery (`Peripheral_Audio.h`) |
| `src/core/LinAppleCore_Input.h` | Keyboard events, modifiers, REPT, rocker switch, game-port switches & pulldowns |
| `src/core/LinAppleCore_Peripheral.h` | Catalog & active slot introspection, `ByteSink` host stream binding, activity polling, card reset, command flush, synchronous command |
| `src/core/LinAppleCore_Snapshot.h` | Atomic file save/load and two-pass in-memory snapshot save/load |
| `src/core/LinAppleCore_Config.h` | Core/Peripheral config get/set/load/save and Host Time Source (host, fixed, offset, custom provider) |
| `src/core/LinAppleCore_Debug.h` | Integrated debugger availability, enable/disable, enter/exit/break/refresh, key/mouse input, XRGB8888 debug frame, 80×48 TUI debug text screen |
| `src/apple2/peripherals/Peripheral_Storage.h` | Composable generic `Media / Storage` interface (Disk II, Harddisk, future storage controllers) |
| `src/apple2/peripherals/Peripheral_Controls.h` | Composable generic `Declarative Controls & Config Schema` interface (SuperSerial, Joystick, Printer, ClockCard, future cards) |
| `src/apple2/peripherals/Peripheral_Controls.h` | Composable generic `Declarative Controls & Config Schema` interface |

## Building as a Shared Library (`liblinapple_core.so`)

Enable `BUILD_SHARED_CORE=ON` in CMake to produce `liblinapple_core.so` using
`src/core/linapple_core.map`, exporting only C99 ABI entry points (`linapple_*`,
`peripheral_command*`, `peripheral_query*`, `peripheral_announce_audio_sources`)
with all internal C++ symbols hidden. The `test-core-exports` CTest
(`tests/check_core_exports.sh`) fails on any exported symbol that the
Header Map's headers, read as C99, do not declare.

### Minimal Python (`ctypes`) Example

```python
import ctypes

core = ctypes.CDLL("./build/liblinapple_core.so")
core.linapple_abi_version.restype = ctypes.c_int
assert core.linapple_abi_version() == 1

core.linapple_init()
core.linapple_set_mode(2)  # app_mode_running
for _ in range(60):
    core.linapple_run_frame(17030)
core.linapple_shutdown()
```

## Frontend Boundary Enforcement

The following check must print nothing on a conforming tree:

```bash
grep -rnE '#include\s*"(apple2/|Debugger/)' src/frontends/ \
  | grep -vE '"apple2/peripherals/(Peripheral_Types|Peripheral_Audio|Peripheral_Storage|Peripheral_Controls)\.h"' \
  | grep -vE '"apple2/peripherals/[a-z_]+/[A-Za-z]+(Commands|Error)\.h"'
```
