# Local verification handoff: export from the command line, and third-party notices (S33), 24 December 2026

**Read this first if you are the agent asked to verify S33 on the owner's PC and laptops.** The Rules of the earlier handoffs apply unchanged: a failing check is a
finding and never a number to re-pin; record each machine's OS, compiler and CMake versions; report on a branch, not `main`.

The work is [card S33](2026-11-27-plan/cards/S33.md). Its queue rows are LT.07 to LT.12 in [the local testing queue](2026-12-05-local-testing-queue.md) under "Round B,
lane b1". Nothing here draws through the engine's renderer, touches a shader, a tick, a hash or a recording. Do [X5's handoff](2026-12-24-x5-local-handoff.md)
first: it is the same packager.

## What it is

- Every package (the one-click and every preset) now holds `licenses/`: `LICENSE`, `THIRD_PARTY_LICENSES.md` and the texts in `licences/`.
- `SupersonicEngine --package <dir> [--preset <name>] [--package-scene <scene>]` packages the project in the working directory with no window. One JSON line on
  stdout; exit 0 packaged, 1 partial, 2 refused.
- `--import-assets` now runs only on a command line that parses.

## What the cloud checked (Linux x64, GCC 13.3, Release with `-DSUPERSONIC_WERROR=ON`)

- `test_exportpreset` 579 checks and `test_packaging` 386 checks, 0 failures.
- `tools/check.sh package`: the engine's own project packaged twice (byte for byte equal, 101 files), the packaged game run from an empty folder on lavapipe under
  Xvfb, five refusals that wrote nothing, and controls that failed as they must.
- `tools/check.sh docs` holds `licences/` to the sources line by line.
- Eleven planted defects, all caught ([2026-12-24-s33-mutants](2026-12-24-s33-mutants/README.md)).

## What the cloud could not check

MSVC; a Windows package and the command in a Windows console (the folder's name is read from the wide command line; that code has been syntax-checked with MinGW,
never run); a launch on real hardware; Magic Portals' and Penumbra's own checks; whether the notices are legally sufficient (this is not legal advice).

## What to do

1. **LT.07** MSVC Release with WERROR: `test_packaging` and `test_exportpreset`, 0 failures (the cloud's counts are above; symlink cases are NOT CHECKED without
   Developer Mode).
2. **LT.08** From the engine checkout, `.\build\Release\SupersonicEngine.exe --package "C:\temp\pkg é test" --package-scene assets/scenes/MainScene.scene`.
   Expect one line with `"ok":true` and exit 0, a folder of exactly that name, the `.dll` beside the copy and `licenses\` present. Read the line in cmd and in
   PowerShell, and redirect it to a file: record what each shows, the `é` included.
3. **LT.09** `--package "C:\Program Files\x" --package-scene assets/scenes/MainScene.scene` without elevation: `"ok":false`, a non-zero exit, no message box.
4. **LT.10** Each laptop: from another directory, start the packaged folder's `SupersonicEngine.exe` with `--frames 300`: exit 0, and `Running as a packaged game`
   in the `supersonic.log` beside the program. It opens a window.
5. **LT.11** PC, Magic Portals at the new engine pin: `tools/ci/test_notice.py` passes (it skips without the submodule; a skip is not a pass).
6. **LT.12** Owner: compare the Android NDK and MoltenVK copyright holders in `THIRD_PARTY_LICENSES.md` with the files of the versions you link (neither is in this
   tree); read `licenses/` in a package; decide about `assets/audio/ambient.wav` (provenance unconfirmed, ships as before); optionally add `engine/licences` to
   Penumbra's three packaging scripts.

## Outcome
