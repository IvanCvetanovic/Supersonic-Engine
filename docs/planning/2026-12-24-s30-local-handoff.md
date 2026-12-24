# Local verification handoff: hot reload of gameplay code (S30), 24 December 2026

**Read this first if you are the agent asked to verify S30 on the owner's PC and laptops.** It says what the cloud built, what it could not check, and what to run, with the result each step
should give written down *before* the run. The rules of the other handoffs apply unchanged: a failing check is a finding and never a number to re-pin; run each executable once (Smart App
Control: a refusal is written down as "not run" and never retried); record each machine's OS, CPU, compiler and CMake versions; report on a branch, not `main`.

The work is [card S30](2026-11-27-plan/cards/S30.md) (its *As built* section lists what differs from the design), branch `cloud/b2`. [UPGRADING.md](../../UPGRADING.md) has the S30 entries.

| Commit | What |
|---|---|
| `cb08184` | step A: the plugin swap held end to end |
| `ec575a6` | step B: the plugin's path is a `std::filesystem::path` to the loader (`LoadLibraryW`) |
| `a18654e` | step C: copies are named `<stem>.loaded<pid>-<serial><ext>` and dead processes' copies are swept |
| `4e22dbe`, `adfe260` | step D: the editor's **Rebuild scripts** (`src/platform/Process.hpp`, `core/ScriptBuild.hpp`), the MSVC PDB rename |
| `a10da6a` | step E: a packaged game loads the plugin only with `"ScriptPlugin": true` |
| `7d21201`, `a9a2e53` | step F: the identity line (it names the plugin, not its per-process copy) and the reload note |

## What the cloud checked

GCC 13.3, x64, Release, `SUPERSONIC_WERROR=ON`: the full `ctest`, `tools/check.sh docs`, `replay`, `headless`, `frames` and `options` (the lane's final report gives the results), the corpus
compare, and a MinGW syntax check of `Process.cpp` and `HotReloadEngine.cpp`'s Windows branches. On Linux, the real editor path was driven once: **Rebuild scripts** built `GameScripts`.
`test_hotreload` is Skipped in one case where the cloud runs as root (the read-only folder).

## What the cloud could not check

Anything compiled by MSVC or run on Windows, a project folder outside the ANSI code page on a real Windows, the PDB rename with a debugger attached, and Smart App Control.

## Steps

1. **MSVC (each laptop).** Build the tip with `-DSUPERSONIC_WERROR=ON`; build and run `test_hotreload`, `test_platform`, `test_scriptabi`, `test_packaging`, `test_gameruntime`,
   `test_simdriver`. *Expect* 0 failures (the `test_platform` floor on Windows is derived, not measured: another count of passing checks is a finding). `test_hotreload`'s swap case loads and
   swaps a DLL through `LoadLibraryW`.
2. **A folder outside the ANSI code page (the PC, once).** Copy a build of the editor and `GameScripts.dll` into a folder whose name has characters your code page lacks (for example Japanese on
   a Latin system), start it from the project root, then rebuild the plugin. *Expect* `loaded GameScripts.dll with N script(s)`, the identity line, and a reload on rebuild.
3. **Rebuild scripts (one MSVC laptop, by eye).** In the editor's Statistics panel, SCRIPT HOST, press **Rebuild scripts** after editing `plugins/sample_scripts/SampleScripts.cpp`.
   *Expect* the build's output in the Console under `Build`, `the build succeeded`, and a reload. Press it again and close the editor mid-build. *Expect* the editor to close at once, no hang,
   no `msbuild` or `cl` process left running (Task Manager).
4. **The PDB (same laptop).** Run the editor under the Visual Studio debugger, press **Rebuild scripts** (or build `GameScripts` in another VS). *Expect* the build to succeed (the old
   `GameScripts.pdb` renamed to `GameScripts.previous.pdb`). A `LNK1201` is a finding: the rename did not help and the card says to drop it.
5. **Two editors in one build tree (Windows).** Start two, rebuild once. *Expect* both reload; copies are `GameScripts.loaded<pid>-<n>.dll`; nothing retries every 250 ms in either log.
6. **A packaged game (the PC).** *File > Package Standalone Game* from a tree with the plugin. *Expect* `"ScriptPlugin": true` in `dist/GameRelease/game.manifest`, and the packaged game
   runs its plugin scripts. Remove the key and run again. *Expect* one warning naming the key and no plugin scripts.
7. **A reload during a replay (any machine).** Record a run of `assets/scenes/RandomWalk.scene`, corrupt its last `checkpoint` hash, replay it and rebuild `GameScripts` while it runs.
   *Expect* `Replay diverged at tick ...` and then `Note: the script plugin was reloaded 1 time(s) during this run, ...`.

## Outcome

