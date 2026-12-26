# Local verification handoff: the random service, the seed, the particles and the legs of the proof (S8), 28 November 2026

**Read this first if you are the agent asked to verify S8 on the owner's PC and laptops.**
It says what S8 changed, what the cloud session has and has not checked, and what to run, in order, with the result each step
should give written down *before* the run. It is the seventh document of this kind (the others:
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md),
[2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md),
[2026-11-28-s6-local-handoff.md](2026-11-28-s6-local-handoff.md),
[2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md)). Their Rules (the E0 handoff's six) and recipes apply here
unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most
important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's
OS, CPU, GPU, driver, compiler, CMake and SDK versions (the RTX laptop's are still unrecorded); report on a branch, not `main`.

The work is [card S8](2026-11-27-plan/cards/S8.md) of the [detailed plan](2026-11-27-detailed-plan.md): the engine's random numbers
(named, salted streams on one portable integer generator, in the state hash once drawn from, restarted by a scene load), a seed that
travels with a recording, the engine's particles moved off a process-static `std::mt19937`, the script ABI's random block (14.3),
and the legs of the cross-platform determinism proof that can be closed. It sits on branch `integrate/wave0a`, after X2, S4, S6 and S7.
**The code to verify** is the tip of that branch at which this file exists. The commits:

| Commit | What |
|---|---|
| `280bb4f` | steps 1 to 6: `RandomService` and `RandomStream`, `tools/random_ref.py` and `test_random`, the state-hash term, the scene-load reset, the run seed (`ClaimRunSeed`, `Reseed`, `PinRunSeed`) and the replay `seed` line (version 3), the engine's particles on a stateless keyed draw with a runtime-only `spawnCount`; UPGRADING has two entries for it |
| `03fe194` | step 7 and the soak: script ABI 14.3 (`ctx->rng`), `RandomWalkScript` and `assets/scenes/RandomWalk.scene`, the physics-free soak in `test_determinism`, the seed probe (`tools/verify-seed-probe.sh`, a layer in `tests/replay_stall_host.cpp`); UPGRADING has one entry |
| the closing commits | the commit hashes in the ledger headings, the summary entry, ARCHITECTURE 8c and 8e and the section 6 paragraph, README and AGENTS, `docs/planning/2026-11-28-measured-determinism-legs.md`, the card's as-built note, the tracker row, this file |
| `ca6d21b` | the fix pass, after three reviews of the two commits above: the recording keeps the seed a game CLAIMED (`RandomService::ClaimedSeed`, which `ToBytes` carries) and not the root it derived from it; `Range` without a clamp that could not fire; the hash's fold order pinned by one hash (13354133636452122143); `random_ref.py --check` that can fail; `RandomWalk.scene` re-saved in the writer's number format (the same values) and checked by `test_random`, which now runs from the repository root; the missing checks and the wording fixes. UPGRADING has one entry ("S8 fix pass"); the check counts below are the fix pass's |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this
directory this is a dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s8`), and do not
edit the sections above it.

## What S8 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has three entries for it and a summary (headings: "Random numbers, the run seed and the particles (S8), in one place ..." the summary,
"Script ABI 14.3: the random block, ...", "Engine particle emitters throw the same fountain ...", "RandomService: portable seeded streams, ..."). In short:

- **`RandomService::Get(registry)`** hands out named streams (`Stream("loot")`), optionally salted (`Stream("loot", RandomService::EntitySalt(registry, entity))`).
  SplitMix64 and the engine's own exact conversions: no libm, no `std::uniform_*`. The salt is the entity's stable id when it has one and its slot when it does not, never
  its handle. Single-threaded by contract: draws belong to the tick.
- **In the hash only once a stream exists**, so no hash moved: `kCanonical`, both trails, 912080616527429447 and every checkpoint of `MainScene` are untouched. A scene load
  drops every stream and keeps the root seed, so Stop then Play and a replay's second launch draw what the first did.
- **The run seed.** The root seed is 0 until something sets it. A game that wants a different run each time calls `ClaimRunSeed(entropy)` once in `OnAttach` and uses the number it
  is given back; `--record` writes a claimed seed as a `seed <16 hex digits>` line (the file is version 3; a recording that claimed none is the version 2 file it always was) and
  `--replay` pins it before any layer attaches.
- **Engine particles** (an `ParticleEmitterComponent`) throw a keyed, stateless sequence: the same on every Play, at every frame rate, whatever other emitters exist, on every
  standard library. **The one picture that moves:** `MainScene` and `AllPasses` each have one emitter and throw a different fountain now, in the emitter's pixels only.
- **ABI 14.3.** `ctx->rng`: `unit`, `range`, `intRange`, `chance` over a named stream, shared (`perEntity` 0) or the calling entity's own, keyed by the ENGINE from the entity's
  id. The context is 144 bytes on a 64-bit build (136 before). A 14.0 to 14.2 plugin keeps loading.

**Values that moved on purpose: none in any engine hash.** What moved: `test_scripts`' minor pin (2 to 3) and `test_scriptabi`'s table of blocks (a row for 14.3), and the
two scenes' emitter pixels. New values that did not exist before: the soak's twenty constants, `RandomWalk`'s checkpoints, the particle pins, the golden tables.

## What the cloud checked, and how far that goes

GCC 13.3 and Clang 18.1.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb unless a line says otherwise.

- **Build:** every target, no warning, `GameScripts` included (built with `-Werror=conversion`), on both compilers. No shader build was possible (no `glslc`);
  `git status -- assets/shaders` is empty.
- **Every ctest entry passes, on both compilers** (74: 73 suites and `test_reporttext`), with `SUPERSONIC_REQUIRE_DEVICE=1`. Last line of each suite S8 touches, the numbers to
  compare a different compiler against: `test_random` 503 checks, `test_particles` 50 (5 before), `test_determinism` 242 (194 before), `test_replay` 377 (329), `test_scripts` 87
  (79), `test_scriptabi` 491 (437; run from the repository root, it reads the header), `test_hotreload` 50, `test_events` 246, `test_lookup` 151, `test_timecontrol` 1011,
  `test_detmath` 35.
- **`tools/check.sh docs`** (73 suites counted and documented, and the golden tables compared with `python3 tools/random_ref.py --check`).
- **Replays, on both compilers' engines, each pinned with `--expect-checkpoints` and each catching its corrupted checkpoint at its last tick:** `MainScene` (180 of 180; `4b4f6070b2b09b25
  d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`), `TimeStutter` (105 of 105; `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`), `SignalDemo`
  (`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`) and the new `RandomWalk` with the real plugin (180 of 180; ticks 0, 60, 120, 180
  **`f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`**; two recordings of the same run are byte for byte equal). Checkpoint 0 is before any draw.
- **The seed through the real app (`tools/verify-seed-probe.sh`), on both compilers:** the recording is version 3 with a `seed` line, the replay's layer asks for other entropy and is
  given the recorded seed back and reproduces 130 of 130, and the two controls (the same file with its seed line removed, and with another seed) fail at tick 0. Mutating the app's
  capture away fails step 1; mutating its pin away fails step 2.
- **The pictures.** A "before" engine is the same build with the OLD `ParticleSystem.cpp` linked ahead of the new library. `MainScene` (`--hidden --frames 120 --fixed-step --window
  1280x720 --screenshot`, 755 x 389) md5 f640f118318094bd8cd70f81d1b8efa2 before and 34cf89ee4bf4c9db0ca2bcaf4abdf0b2 after; `AllPasses` 41ace5642f284c38675b8c855374731a and
  5f415fbedd39e67fac8de9f114bd7fdb. The two differ in 268 pixels inside a 34 x 97 box around the emitter, in both scenes; the Clang-built engine renders the "after" byte for byte.
  To the agent that rendered them both look like a thin stream of small orange sparks rising beside the sphere (that is an agent's reading, not a person's: L5 is the person's).
  Lavapipe pixels are a same-machine oracle and not a portable golden. The pictures themselves are NOT kept in the repository (the repository's rule for pictures is md5s, as
  `tests/fixtures/` does); the "before" is rebuilt in L5.
- **After the fix pass, on both compilers:** every target builds with no warning, all 74 ctest entries pass, with the counts above; `tools/check.sh docs`; `tools/verify-replay.sh` pinned on `MainScene`, `TimeStutter` and `RandomWalk` (GCC) and on `MainScene` and `RandomWalk` (Clang), `verify-replay-stall.sh`, `verify-hold-probe.sh` and `verify-seed-probe.sh` (now with a layer that derives its root from its claim, which a recorder that keeps the root fails at step 1); `tools/verify-frames.sh` on `AllPasses` (the same picture twice, and a later frame differs). `tools/check.sh frames` as a whole and `asan` were not re-run.
- **Failing first.** `test_random` and `test_replay`'s seed cases did not compile before (`core/RandomService.hpp`, `InputRecording::hasSeed`); the two particle cases that need only
  the old API failed on the old code (a second run threw other particles; adding an emitter changed another's); `test_scripts` and `test_scriptabi` did not compile before 14.3; with
  the state-hash term disabled 5 checks of `test_determinism` fail; with a scene load that did not reset the service 6 checks of `test_random` fail.
- **Mutations, each reverted and each caught** (eight, counting the disabled hash term above): a handle-salted stream, `Below` without its rejection loop, `Chance` with `<=` (after two
  edge-of-the-grid cases were added that reach a draw of exactly 0 and of 1 - 2^-24), the per-entity flag ignored and the ABI salt taken from the token (the soak's twenty constants all
  move in both), the recorder's seed capture removed (the probe fails at step 1), the replayer's pin removed (it fails at step 2).
- **ASan, UBSan and LSan** over the 21 suites S8 touches or builds on (`test_random`, `test_particles`, `test_determinism`, `test_replay`, `test_scripts`, `test_scriptabi`, `test_hotreload`,
  `test_events`, `test_lookup`, `test_layerstack`, `test_serialize`, `test_undo`, `test_entityids`, `test_hierarchy`, `test_timecontrol`, `test_input`, `test_uiinput`, `test_contacts`,
  `test_launchoptions`, `test_componentfields`, `test_materials`, with the plugin libraries they load): the existing tree `build-check/asan` (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`,
  `ASAN_OPTIONS=detect_leaks=1`, `UBSAN_OPTIONS=halt_on_error=1`), every one exits 0 with the Release counts and nothing from a sanitizer. `tools/check.sh asan` itself was not run (so `test_device` and
  `test_gpupass`'s known Mesa leak was not in play), and the engine executable and the host were not built under a sanitizer.
- **ThreadSanitizer was not run, and is not applicable:** S8 adds no thread, atomic or lock (the particle spawn pass stays serial and the draws are the tick's).
- **No committed `.spv` changed.**
- **Not run in the cloud, and so your list:** anything under MSVC; a second CPU; both laptops' pictures; both games; libc++ (installing its packages was refused by the permission
  system in the cloud session, so it was not attempted); arm64, macOS, Android; the PowerShell twin of `verify-seed-probe.sh` (there is none, and no PowerShell in the cloud).

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 74 entries pass; every suite's last line as above | no platform-conditional code in S8's suites; `test_scriptabi` and `test_timecontrol` read files from the repository root (ctest sets it) |
| `python3 tools/random_ref.py --check tests/test_random.cpp tests/test_particles.cpp` | exit 0, silent | the tables are generated; this proves the file was not edited by hand |
| `test_random` on MSVC | 503 checks, 0 failures: every golden row | integer arithmetic and exact float conversions; a failing `Range` row would mean `/fp:contract` or a fused multiply-add |
| `test_particles` on MSVC | 50 checks; the eight pinned velocities and the seed-5 one equal | the draws are the same integer hashes; the float expression is one subtract and one multiply per axis, one multiply and one add for y |
| `test_determinism` on MSVC | 242 checks; `kCanonical` 9336017844395371136, both trails, 912080616527429447 AND the soak's twenty constants | the soak was generated on GCC and agrees on Clang. A mismatch on MSVC is a finding about MSVC (the generator, the conversions, the script path or the hash); `kCanonical` on MSVC is also the first measurement of the MOVED constant there |
| `MainScene` replay | 180 of 180; checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` | unchanged since X2 |
| `RandomWalk` replay, `GameScripts.dll` beside the executable | 180 of 180 on MSVC and on both CPUs; `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823` | six walkers moving by float adds and drawing integers: no solver, no libm. A difference from GCC with the laptops agreeing is a compiler difference to report; a difference between the laptops is a cross-CPU finding |
| the seed probe by hand (L4) | version 3 file with a seed line; the replay's layer is given the recorded seed back and reproduces 130 of 130; each control fails at tick 0 | the same two app lines on every platform |
| the picture of `MainScene` on each laptop | a stream of sparks rising from the emitter that reads as a fountain; the two laptops' pictures agree in the emitter's pixels | the draw is CPU-side; the GPUs may differ elsewhere (nobody has measured that) |
| both games, own suites | the same verdicts and check counts as against the engine they pin or the E0 one | neither uses the engine's random service, particles, replay or plugin ABI (searched; see the ledger) |
| libc++ on x64 Linux (L7) | `test_random` 503, `test_particles` 50, `test_determinism` 242 and every golden row | the only thing the soak and the golden tables are for is the absence of `std::uniform_*` |

## The checklist

### L1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
python tools/random_ref.py --check tests/test_random.cpp tests/test_particles.cpp
```

Expect zero warnings and 74 passing entries (`test_device` and `test_gpupass` Skipped without a device or a window is the machine and not a pass). Compare the last line of
`test_random` (503 checks), `test_particles` (50), `test_determinism` (242), `test_replay` (377), `test_scripts` (87) and `test_scriptabi` (491). Build the plugin with warnings as
errors: `cmake --build build --config Release --target GameScripts` (expect no warning under `/W4 /we4244 /we4267`; the new script is `randomWalkScript`).
**A failing golden row is the finding**: it means this compiler changed what an integer or a float expression means. Report the table, the row index and the two numbers; do not edit the
table, and do not regenerate it from the C++ (it is generated by `tools/random_ref.py`, in another language, on purpose). A soak mismatch prints all twenty hashes the build got:
report them all.

### L2: The pinned legs on both laptops

Run `test_random`, `test_particles` and `test_determinism` on the Ryzen 7 250 and on the i7-12700H, from the repository root, and report each last line. **Expect the same
numbers on both and the same as the cloud's.** These three are the cross-CPU leg of the proof for the generator, the particle draws, `kCanonical` and the soak, and they cost
seconds. If `kCanonical` differs on MSVC from 9336017844395371136, that is the first measurement of the moved constant on that compiler: report the number and which of the three
earlier values (6794834318059694172, 881310125714727098, 7854318744396420989) it equals, if any.

### L3: The replays, MSVC and across the CPUs

1. `pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"` on `MainScene`:
   180 of 180, the corrupted checkpoint caught at tick 180.
2. The same with `-Scene assets/scenes/RandomWalk.scene -ExpectCheckpoints "0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823"`, with `GameScripts.dll`
   beside the engine executable (`cmake --build build --config Release --target GameScripts`). The script says `NOT CHECKED` and fails if the plugin is missing.
3. **The cross-CPU run, with the engine's own flags** (AGENTS.md, "Recording a run and playing it back"): on the AMD laptop,
   `SupersonicEngine.exe --hidden --frames 600 --fixed-step --scene assets/scenes/MainScene.scene --record a.replay`; copy `a.replay` to the Intel laptop and run
   `SupersonicEngine.exe --hidden --frames 600 --fixed-step --scene assets/scenes/MainScene.scene --replay a.replay`. **Expect `Replay reproduced 600 of 600` and exit 0;** then the reverse
   (record on Intel, replay on AMD). `MainScene` reads no input and no random numbers, so this proves the physics across two CPUs and drivers; repeat it on `RandomWalk` with the plugin
   (`--scene assets/scenes/RandomWalk.scene`), which proves the random draws, the script path and the hash across them. Control: change one hex digit of one checkpoint line in a
   copy; expect a non-zero exit and `diverged at tick`. Run each executable once; `--hidden` needs a console it can share (AGENTS.md, "Running without a person watching").

### L4: The seed through the real app, on Windows (by hand: there is no PowerShell twin)

```
$env:SUPERSONIC_SEED_PROBE = "1"
build\tests\Release\replay_stall_host.exe --hidden --frames 130 --fixed-step --scene assets/scenes/MainScene.scene --record seed.replay
Get-Content seed.replay -TotalCount 1                      # SUPERSONICREPLAY 3
Select-String -Path seed.replay -Pattern '^seed '          # one seed line
build\tests\Release\replay_stall_host.exe --hidden --frames 130 --fixed-step --scene assets/scenes/MainScene.scene --replay seed.replay
# exit 0; "Replay reproduced 130 of 130"; the [SeedProbe] line of this run says "claimed <other number>, in force <the first run's number>"
(Get-Content seed.replay | Where-Object { $_ -notmatch '^seed ' }) | Set-Content noseed.replay
build\tests\Release\replay_stall_host.exe --hidden --frames 130 --fixed-step --scene assets/scenes/MainScene.scene --replay noseed.replay
# non-zero exit, "diverged at tick 0"
(Get-Content seed.replay) -replace '^seed .*','seed 00000000000000a5' | Set-Content other.replay
build\tests\Release\replay_stall_host.exe --hidden --frames 130 --fixed-step --scene assets/scenes/MainScene.scene --replay other.replay
# non-zero exit, "diverged at tick 0"
```

With `bash` (Git for Windows), `bash tools/verify-seed-probe.sh --host build/tests/Release/replay_stall_host.exe` runs all four steps. **Expect the verdict above.** If a control
reproduces, report it as broken: a replay that cannot tell the seed from another proves nothing. (A file written on Windows may carry `\r\n` line endings: the reader strips a trailing `\r`,
and `Set-Content` may add one; if `seed` then fails to parse, say so, it is not what this checks.)

### L5: The look (eyes), both laptops

```
SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot C:\abs\path\mainscene_after.png
```

Open it. **A person judges:** there is a thin stream of orange sparks rising from a point beside the sphere, and it reads as a fountain and not as noise, a smear or nothing. Do the same for
`assets/scenes/AllPasses.scene`. The two laptops' pictures should agree in the emitter's pixels. Nothing else in S8 touches the GPU.

There is no reference picture to compare against: the cloud's lavapipe renders are not kept (only their md5s, in the table above and in the ledger, which lavapipe alone reproduces). For the
"before", check out `81c3c7c` (the S7 tip) in a second tree, build it, and run the same command with `--screenshot ...\mainscene_before.png`. Make both pictures of a comparison with engines that
treat materials alike: an engine with `tools/verify-capture-scene.sh` no longer restyles them half way through a captured run, and the S7 and S8 tips do, so make the "after" of this comparison at the S8 tip (`f02a89f`). The two pictures should differ in about 270
pixels inside a box of about 34 x 97 around the emitter (the cloud's 755 x 389 render) and nowhere else, and the "before" is the old generator's fountain. If both look wrong to the eye, or
differ outside the emitter's box, that is the finding.

### L6: Both games

Build each game against the engine tip, on a scratch branch with nothing pushed and one build directory per engine, as [E8 of the E0 handoff](2026-11-28-e0-local-handoff.md) and
[S5 of the S6 handoff](2026-11-28-s6-local-handoff.md) do:

- **Penumbra** (pin 1a05128): `tools\build.bat`, then `build\tests\test_pn_all.exe` once. Expect identical verdicts and check counts at the pin and at the tip (`test_pn_render_hud` was red
  on the PC before any engine change: the same red is not a finding, a different count is).
- **Magic Portals** (pin 1fc77be): `tools\parity\port_build.bat`, then `test_mp` once. **Expect 99 suites, 0 failures, 291,269 checks on Windows**, the number the E0 handoff records at
  1fc77be and at `36ef7ef`, and the same at the tip; then the canary suites E8 names (`test_mp_routes`, `test_mp_timebase`, `test_mp_contact_order`, `test_mp_wake`, `test_mp_hinge`,
  `test_mp_movers`, `test_mp_demolish`, `test_mp_geometry`, `test_mp_levels`).

**Expect the same verdicts and check counts as against the E0 engine:** neither game uses the random service, the engine's particles, the replay or the plugin ABI, and the new names
(`RandomService`, `RandomStream`, `SupersonicScriptRandom`) collide with nothing either defines (searched; `rng` appears in both only as a local or parameter name). A game suite that
moves is a finding; say which and by how much.

### L7: Closing the open legs, when something exists to run them on

None of this can be done by the laptops' agent unless noted; each is a command and an expected outcome, so whoever has the thing can close the leg without reading the card.

- **libc++ on x64 Linux** (anybody with apt and a few minutes; the cloud session was refused permission to install packages):
  ```
  sudo apt-get install -y libc++-18-dev libc++abi-18-dev
  cmake -S . -B build-libcxx -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
        -DCMAKE_CXX_FLAGS="-stdlib=libc++" -DCMAKE_EXE_LINKER_FLAGS="-stdlib=libc++" -DCMAKE_SHARED_LINKER_FLAGS="-stdlib=libc++"
  cmake --build build-libcxx --parallel 2
  SUPERSONIC_REQUIRE_DEVICE=1 xvfb-run -a ctest --test-dir build-libcxx --output-on-failure
  ```
  Expect every entry green with the check counts above. A libc++ build may need source changes (a header the engine gets from libstdc++ transitively): that is a finding and a fix, not a
  reason to skip the suites. The leg is worth having because it is the one that tests what the golden tables are for.
- **arm64 Linux**: dispatch the CI workflow when Actions minutes return (or run the same `ctest` on any arm64 machine). Expect `test_random`, `test_particles`, `test_detmath`,
  `test_determinism` (`kCanonical` and the soak) and `test_replay` green. A `Range` row failing there is the first thing to suspect: `-ffp-contract=off` is on for the engine
  (`CMakeLists.txt`) and for `GameScripts`; clang for arm64 fuses by default without it.
- **macOS (Apple clang, libc++, arm64)**: `cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON && cmake --build build --parallel && ctest --test-dir build --output-on-failure`. Same expectation.
- **Android**: build the suites with the NDK (arm64-v8a, then armeabi-v7a), `adb push` each `test_*` and run it from a directory that holds `assets/` and `src/core/ScriptPluginApi.h`.
  Expect the same last lines. armeabi-v7a is the one to watch: 32-bit ARM NEON flushes denormals to zero by architecture, and nothing in this repository addresses it. The integer generator is
  unaffected and float physics may not be.

When one of these is run, add it to [2026-11-28-measured-determinism-legs.md](2026-11-28-measured-determinism-legs.md) with the machine, the compiler, the commit and the result.

## Owner decisions this card asked, and what the code chose

The card's open questions had defaults; the code follows them. If you disagree with any, say so in the Outcome.

- Default root seed a constant 0 (determinism stays the default), `ClaimRunSeed` for a game that wants variety. **No scene-authored seed, no `--seed` flag** (a flag is the games' surface).
- Engine particles stay per-frame and cosmetic, out of the hash: two replays of one recording draw particles at different frame times, which is the intent.
- No `Normal()` distribution (it needs a public `DetMath::log` and new golden rows); add it when a shooter's spread needs it.
- The live games keep their own generators (Penumbra's sequence is part of its goldens; Magic Portals' baselines are outside the repository and Windows-only).
- A per-entity stream is keyed by the stable id (X2 landed), with the slot as a fallback for an entity with none. `test_random` pins that EnTT 3.13.2 permutes slots after a destroy.

## How to report

Append an Outcome to this file on `local-verification-s8`: per step, passed, failed or not run, with the exact numbers and the last line of each suite, **surprises first**. Record the machine
(OS, CPU, GPU, driver, compiler, CMake, SDK). Do not edit a golden table, a soak constant or a recorded checkpoint to get green: a value that moved is the finding.

## Outcome

(empty until the local run)
