# Security Policy

## Supported Versions

| Version    | Supported |
| :--------- | :-------: |
| `>= 3.0.0` |    Yes    |
| `< 3.0.0`  |    No     |

## Reporting a Vulnerability

Report suspected security vulnerabilities privately via GitHub's
[Private Vulnerability Reporting][advisory] form. Do not open a public issue or
pull request.

Please include:

- LinApple version or Git commit SHA, frontend (`sdl3`, `sdl2`, `sdl1`, `tui`,
  or `headless`), and OS/architecture
- Minimal reproduction steps and any trigger file (disk image, snapshot, or
  config)
- Sanitizer output (`ASan`/`UBSan`) or stack trace, if available

We aim to acknowledge reports within 7 days and coordinate disclosure with a
patched release (typically within 90 days).

## Scope

LinApple's security boundary is protecting the **host** from untrusted media
and emulated guest code.

### In Scope

- **Image and archive parsers:** Memory corruption, integer overflows, path
  traversal, unsafe temp-file handling, or resource exhaustion (e.g., zip
  bombs) when loading untrusted disk/hard-disk images (`.dsk`, `.do`, `.po`,
  `.nib`, `.nb2`, `.woz`, `.2mg`, `.hdv`, `.iie`, `.apl`, `.prg`, or compressed
  archives).
- **Snapshot loading:** Host memory corruption from malformed save states.
- **Guest-to-host escapes:** Emulated 6502/65C02 code corrupting host memory or
  escaping host I/O boundaries.
- **FTP client (`ENABLE_FTP`):** Memory corruption or local path traversal from
  untrusted FTP responses or directory listings.
- **Config and script parsers:** Host memory safety bugs in `linapple.conf`,
  debugger scripts, or `--basic-sync` inputs.

### Out of Scope

- Bugs confined to the emulated Apple II (guest crashes, hangs, or guest-side
  disk corruption).
- User-configured host access: shared peripheral plugins
  (`BUILD_SHARED_PERIPHERALS`, which run native code in-process from a matching
  build), Super Serial Card host device/PTY/file wiring, printer output files,
  `--script`, and `--basic-sync` targets.
- Plaintext FTP transport (inherent to FTP).
- Upstream dependency bugs (SDL, `libcurl`, `libzip`, `zlib`) unless caused by
  LinApple's usage or packaging.

## Sanitizers and Hardening

Reproducers can be verified with `-DENABLE_ASAN=ON -DENABLE_UBSAN=ON` or the
Clang `libFuzzer` targets in `tests/fuzz/` (`-DENABLE_FUZZING=ON`). For
untrusted-input or headless deployments, unused features and cards can be
compiled out (e.g., `-DENABLE_FTP=OFF`, `-DENABLE_DEBUGGER=OFF`,
`-DENABLE_PERIPHERAL_<NAME>=OFF`; see `BUILD.md`).

[advisory]: https://github.com/linappleii/linapple/security/advisories/new
