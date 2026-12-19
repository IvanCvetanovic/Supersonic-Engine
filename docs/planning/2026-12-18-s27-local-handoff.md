# Local verification handoff: feedback and juice (S27, steps 1 to 5), 18 and 19 December 2026

**Read this first if you are the agent asked to verify S27 on the owner's PC and laptops.**
It says what S27 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-18-s18-local-handoff.md](2026-12-18-s18-local-handoff.md),
[2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are
not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for
screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S27](2026-11-27-plan/cards/S27.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane D, on branch `wave3/d`, on top of `3e4620e` (the Wave 3 integration tip: S15, S16, S17, S18 and
X6 are in). **The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real GPU, heard it on a real audio device, used its Inspector field with a mouse, or run
it in a game: the cloud has no GPU, no ears, no pointer and no game that plays an effect.** Everything below that says "listen", "look" or "click" is the part that is yours. The commits are listed in the card's As
built and the tracker row; the steps: card, step 1 (`TimedDestroyScript`), step 2 (the presentation random stream and the `SoundCue` asset; then the `Cue` key on an audio source), step 3 (`Effects::Play` and `Stop`,
the queued form, the script ABI's effects block, 14.15, the sample `EffectDemoScript`), step 4 (the glue from an animation event to a sound or an effect), step 5 (the pooling measurement: a number, and no pool), then
the closing commits (the mutation pass and the tests its survivors asked for; the card's As built, the tracker row and this file).

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s27`), and do not edit the sections above it.

## What S27 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has six S27 entries (step 5 down to step 1, newest first); ARCHITECTURE.md 8h is the one place that explains the set. In short:

- **Nothing a game already has moved.** No replay pin, picture, default, bench checksum or speed count changed. The one new scene key is `Cue` on an `AudioSource`, written only when set, so a scene without it is
  byte for byte what it was. The tick gained ONE statement, inside its `sprites` block (`AnimationFeedback::DispatchSprite(registry, clock.tick)`, after `TweenSystem::Update`), which returns at once for a world whose
  flipbooks have no event named `cue:` or `fx:`; the twenty step names are unchanged.
- **An effect is simulation state; what it draws and sounds is presentation.** An effect is a prefab made by `Effects::Play` (from a script's `playEffect`, or from a sprite event named `fx:<prefab>`), an ordinary entity
  that is in the state hash from the tick it is made until the tick it is destroyed. What ends it is a built-in script, **`TimedDestroyScript`** (parameter `Lifetime`, in seconds, read as TICKS of the fixed step and rounded
  to the nearest, never fewer than one): a counter in the script's hashed state, so the entity is destroyed on exactly the Nth run of the script and a replay agrees. **Its particles, its sound and a cue's pick are
  presentation**: they are in no hash and no recording. The particles age by the dial's `worldDelta` (S7), so a hit-stop, a hold and a pause freeze them with the entities and a time scale slows both (the first form of this document said they follow the frame's delta and ignore a hit-stop, which the review pass corrected); an effect destroyed on a tick cuts its particles, by about a tick of the clock.
- **`SoundCue`** (a `.cue` JSON file, `core/SoundCue.hpp`): a list of clips with weights and a Mode (`Random`, `Shuffle`, `NoRepeat`), a Volume and a Pitch range and a Cooldown. `Resolve` is a pure function of (cue,
  counter, key, ordinal, the cue's own memory); the draw is **integer arithmetic over S8's mixing** (`PresentationRandom`), and no simulation stream is touched. An audio source with `Cue` set starts the clip the cue
  chooses each time it starts, at the cue's volume and pitch times its own; `soundFile` is not read. A cue is never in the audio ledger or the hash.
- **`Effects::Stop` and `stopEffect`** stop the emitters of an effect's subtree and end the entity after the longest particle lifetime in it (`TimedDestroyAt`, never later than the effect's own lifetime).
- **Script ABI 14.15**: `ctx->effects`, a block of an opaque and two calls (`playEffect(path, position, params)` returning the token the root WILL have, `stopEffect(token)`), a 32-byte `SupersonicEffectParams` (flags,
  colour, count scale, lifetime). The context is 56 + 18 pointers, 200 bytes on a 64-bit build. 256 spawns a tick, shared with `spawnPrefab`; 256 stops a tick. There is deliberately no `playCue` in the ABI.
- **The glue** (`core/AnimationFeedback`): an animation event whose NAME starts `cue:` or `fx:` names a cue or a prefab. A SPRITE event is a function of hashed state, so `fx:` queues a spawn applied in the same tick's
  `commands` step and `cue:` queues a presentation request the audio system drains on the frame. A SKELETAL event is frame state: `cue:` plays, `fx:` is REFUSED (counted, and logged once), because an entity made from
  the frame clock would make the hash a function of the frame rate.
- **Not built, by decision or by measurement**: a pool for effects (an effect costs 5.8 microseconds and 34 allocations to make and destroy on the cloud box, 0.010 ms of a 60 Hz frame at 100 effects a second; a pool
  is 1.16x to 1.29x faster against a gate of 2x), a bundle that plays a sound, an effect, a shake and a hit-stop at once (the pieces stay separate), `.cue` as an asset-database kind (a cue is a plain path).

**Values that moved on purpose: none.** Values ADDED: the golden tables in `tests/test_feedback.cpp` (the key and the three draws of eight inputs, the weight units, and the Python-transcribed picks), generated by
`tools/cue_ref.py` and held by `tools/check.sh docs` (`cue_ref.py --check`); the ABI pins for 14.15 (context 200 bytes, `effects` at offset `56 + 17 * sizeof(void*)`, the block's three slots) in
`test_scriptabi`. `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk`
`f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, `AnimationDemo` and `CameraFollowDemo` as the cards
that added them recorded; the bench's four checksums and the speed counts are untouched (no physics, transform or counted work changed). **One value is a same-machine RECORD and not a pin**:
`tests/smoke/feedback_glue.scene` (a flipbook whose events name an effect and a cue) run by `SupersonicHeadless` for 120 frames prints `hash=75fd08f1d06f5122` on the cloud's GCC 13.3; L2 compares it on your
machines and a difference there is a finding, not a number to adopt.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise. The logs are in `/home/user/w3-evidence/S27/` on the cloud box and are not in git.

| Gate | What it showed |
|---|---|
| Every new case failed first | against stubs with the final signatures or the previous code, each suite's log kept: `test_feedback` 439 checks and 84 failures (step 1), 19737 and 17001 (step 2a), 19804 and 32, `test_serialize` 1405 and 5, `test_undo` 553 and 1 (step 2b), 19874 and 44, `test_scripts` 362 and 2, `test_scriptabi` 1424 and 6 (step 3), 20025 and 16, `test_simdriver` 1994 and 7 (step 4), none of them a crash. The cases the mutation pass asked for failed first as mutants (below) |
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (at the closing commit) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 98 entries: 96 passed, 2 Skipped by their own lines (`test_inputmap`, no comma locale; `test_hotreload`, the cloud runs as root), 0 failed (at the close of the step; the review pass of 19 December reran it: see below). `test_feedback` 20541 checks, `test_scripts` 375, `test_scriptabi` 1424, `test_serialize` 1405, `test_undo` 553, `test_simdriver` 1994, `test_audio` 730, `test_particles` 84, `test_hotreload` 116 (its one Skipped leg named) |
| `tools/check.sh docs` | passed (96 suites counted in README, AGENTS.md and CONTRIBUTING.md; the cue golden table equal to `tools/cue_ref.py`'s) |
| `tools/check.sh replay` | exit 0: every pinned recording reproduced (the six pins, the parented and interpolated worlds K9 to K12), both corrupted-checkpoint controls caught at their ticks, the stall test and the seed probe with its two controls held |
| The simulation corpus `compare` against the Wave 1 base | `trace`, `recording.replay` and `exit` of all 29 lines identical (70 files) |
| `tools/check.sh headless`, `frames`; `tools/fixtures.py diff` | the link check passed with every control held; `frames` passed (every control held); 11 of 11 fixture pictures identical to the Wave 3 gate's engine |
| `tools/check.sh options` and `speed` | both exit 0: the OFF tree and a game's view of the engine (`tests/subproject`, with its control that must fail) and the four speed scenes' `[Counts]` and `[Sim]` blocks equal to `tools/speed/counts.json` exactly (`speed selftest` 117 checks, 0 failed; milliseconds are not compared without a machine id) |
| Clang 18.1.3, `-Werror`, its own tree | every target builds with no warning (`-Werror`; 439 build steps, exit 0); all 98 `ctest` entries pass (the same two Skipped as under GCC); the eleven touched suites report exactly GCC's check counts (`test_feedback` 20541, `test_scripts` 375, `test_scriptabi` 1424, `test_serialize` 1405, `test_undo` 553, `test_simdriver` 1994, `test_audio` 730, `test_particles` 84, `test_sprite` 411, `test_tween` 562, `test_skeletal` 465); `SupersonicHeadless` built by Clang reproduces all six replay pins (`MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo`, `CameraFollowDemo`) with both corrupted-checkpoint controls caught, and records and replays `tests/smoke/feedback_glue.scene` to the same `hash=75fd08f1d06f5122` as the GCC build |
| The mutation pass | 105 hand-written mutants: 101 killed, 4 alive and argued equivalent (the first run left 19 alive and 6 that did not build); statement deletion over the 421 statements the card added to nine files: 183 killed, 196 not a mutant, 42 survivors of which 27 were killed by cases written for them and 15 are argued in the README of `2026-12-18-s27-mutants`. 20 new cases and 9 extended ones came of it |
| `tests/smoke/feedback_glue.scene` as a packaged game on lavapipe, `--hidden --no-audio --fixed-step --window 640x360` | each of frames 8, 20, 30, 36 and 44 rendered twice: the two PNGs byte for byte equal every time. Frames 8 and 20 are one picture (md5 `775120e0dcf5a1356f84e1582decd5bd`: the burst made at tick 10 is still inside the one-metre cube that carries the flipbook), frames 30, 36 and 44 each differ from it (57, 39 and 15 pixels, all within x 312 to 325, y 124 to 165, the largest channel delta 41): a handful of faint orange and red dots above the cube's top edge. **That is small.** A same-machine record (md5s `35b1dd9704f26b7fa0734c21e1ff5dfb`, `ff8a3d2001e5812ce3efc404978dcba1`, `81b41c2ca2b0be4a8bcd18e8f77421e3`), the layers off (the Release tree's default), no validation. The `[Sim]` block of the 20-frame run read one particle emitter, 24 live particles and one script run a frame |
| `spawn_bench` (a tree of its own, benchmarks ON) | `Effects::Play` of a two-entity prefab with two emitters and a lifetime script, destroyed, 10,000 times: 5.8 microseconds and 34 allocations each (three runs within 0.5 percent); a pool's best case is 1.16x to 1.29x faster than instantiate and destroy; no pool built. A same-machine record, never asserted |
| `git status -- assets/shaders` | empty: no GLSL, no `.spv`, no shader lock row |

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **MSVC**, a **Debug** build with the CRT's asserts, and `test_hotreload` as a user who cannot write into the plugin folder | Nothing was built with MSVC; the cloud runs as root so `test_hotreload` ends Skipped | L1 |
| **The golden tables and the Python transcription on another compiler or CPU** | Only GCC on x64 (and Clang 18 on the same CPU) ran them. The pick is integer arithmetic and the ranges are one double expression rounded once, so another conforming build should agree, but nothing has proved it on MSVC, libc++, arm64 or Apple silicon. A difference is a finding (a fused multiply-add the build allowed, an x87 build), never a value to re-pin | L1, L2 |
| **How a varied cue SOUNDS** on a real audio backend (XAudio2, ALSA, AAudio): whether the variation is audible and natural and a pitch change does not click or zipper | The cloud rendered a headless mixer and compared samples; nothing was heard. A volume of 0.5 to 0.9 and a pitch of 0.85 to 1.15 are numbers a test holds and not a judgement of taste | L3 |
| **What an effect looks like on a real GPU and under the validation layers** | Lavapipe drew the glue scene and its layers are clean, but a software rasteriser says nothing about a real driver's synchronisation or about how a burst of 24 cube particles reads | L4 |
| **The hot-reload swap of `GameScripts` with `EffectDemoScript` running** (the Windows-specific leg) | No Windows box. `test_hotreload` checks the swap and ends Skipped as root | L5 |
| **The Inspector's Cue field with a mouse**: typing a path, Retry Load for a cue that failed, the field applying on Enter or when left and not at every key | A headless ImGui frame in `test_feedback` types, presses Enter, clicks away and presses Retry Load through the real panel; a real window and a real mouse are the owner's | L6 |
| **Magic Portals' and Penumbra's suites against this engine** | Neither repository is on the cloud box and neither may be edited. Neither uses the script plugin ABI, `ScriptComponent`, `AudioSourceComponent` or the emitter; both call `AudioEngine` directly, whose signature is unchanged | L7 |
| **`spawn_bench` on the laptops** | The decision not to build a pool rests on one box's timings | L8 |
| **A cue's shuffle position after a resumed replay** | Not built, by decision: the cue's memory is presentation and is in no recording, so a replay resumed from a checkpoint does not reproduce a shuffle's place in its round (the hash is unaffected: audio is not hashed). Documented in ARCHITECTURE.md 8h | none |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | every entry passes (`test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_inputmap` may end Skipped as in the cloud); `test_feedback` 20814 checks (20541 when the step closed; the review pass of 19 December added 273), `test_scripts` 375 (a build without the plugin runs fewer: its floor is 234), `test_scriptabi` 1424, `test_serialize` 1405, `test_undo` 553, `test_simdriver` 1994 (1980 with no plugin beside the binary, which is its floor), `test_audio` 730, `test_particles` 84, `test_hotreload` 116 | the counts are the cloud's; a platform may differ only in a Skipped leg, never a failure |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo`, `CameraFollowDemo` replays | the checkpoints in `tools/check.sh` (`PIN_*`), unchanged, on MSVC and on both CPUs | S27 adds one statement to the tick that does nothing for a world with no `cue:` or `fx:` event name |
| `python tools/cue_ref.py --check` | prints that the tables in `tests/test_feedback.cpp` agree, exit 0 | the golden is Python's own transcription of the integer pick and the one double expression |
| `SupersonicHeadless --scene tests/smoke/feedback_glue.scene --frames 120` | `result=ok`, `hash=75fd08f1d06f5122`, and the same hash from a recording replayed (`--record` then `--replay`) | the cloud's record; the scene has a flipbook event that makes an effect at cell 1, so the effect's entities are in the hash from tick 10 and gone at its lifetime |
| the glue scene as a packaged game, hidden, twice, at one frame | the same PNG byte for byte, on each of your machines; the picture at frame 20 has no spark outside the cube and the picture at frame 30 has a few | a deterministic run on one machine; the md5s above are the cloud's lavapipe's and are not expected to equal a real GPU's |

## The review pass of 19 December: what it changed in this file, and what it ran

Two independent reviewers read the step and a second pass checked each finding against the code (`/home/user/w3-evidence/S27/review/` on the cloud box, not in git; the card's As built has the table). Four of its results change what you are asked to look at:

- **An effect's particles do not ignore a hit-stop.** They age by the dial's `worldDelta`, which is 0 in a hit-stop, a hold and a pause and the scaled feed otherwise, so they freeze and slow with the world, as the effect's entities do (this file's first form, and the card, said the opposite). Nothing for you to run: L4's pictures are with no dial, and the effect's length is held by `test_feedback` at four frame cadences, under a hold, a hit-stop and a time scale.
- **A cue a sprite event starts is now the same variant at any frame rate** (the drain's ordinal is per tick, not per drain). L3's second-run listening therefore expects the SAME order of clips, which it did not before this pass (see L3). A cue on an `AudioSource` is still frame-keyed and does not repeat.
- **The Inspector's Cue field applies on Enter or when left**, not at every key (L6, step 3 is now a check of that and the rename step is gone: a `.cue` is not an asset-database kind, so nothing follows its rename, and the first form's step could not have passed).
- **`Effects::Play` and `Stop` read a clock step that is not a positive number as the driver does** (1/60). No scene a game has authors one.

What ran at the review pass, GCC 13.3 and Clang 18.1.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb: every target builds with no warning on both; `ctest` 98 entries, 96 passed and 2 Skipped by their own lines (`test_inputmap`, `test_hotreload`), on both (Clang's `test_feedback` 20814, `test_scripts` 375, `test_scriptabi` 1424, `test_simdriver` 1994, `test_audio` 730, `test_serialize` 1405, `test_undo` 553, GCC's the same); `tools/check.sh docs`, `replay` (every pin as pinned, every control caught), `frames` pass; the simulation corpus identical to the Wave 1 base in all 29 lines and 70 files, twice. Not re-run, and why: `physics_bench` and `speed` (nothing under physics or transforms or a count changed), `options` (no CMake change), `headless` (the tick is untouched), the validation tree and the fixtures `diff` (no pass, shader or picture changed; the Inspector is editor UI). The mutation pass of the fixes is in `docs/planning/2026-12-18-s27-mutants/README.md`.

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### L1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and every entry passing in each configuration, with the counts of the table above. **What a failure means:** a `test_feedback` golden that differs is the pick's integer
arithmetic or the range's double expression on MSVC (the finding is the first differing row of `kCueKeys` or `kCueRanges`, and whether `/fp:` flags or contraction explain it); a `test_scriptabi` layout pin that differs
is the 200-byte context or the `effects` offset on another ABI (a struct padded differently: a finding, never an edit of the pin); a `test_simdriver` marker that differs is the source text of the tick, which the
statement `AnimationFeedback::DispatchSprite` moved by being added to the `sprites` block.

### L2: The replay pins, the cue transcription and the glue record, on each machine (Windows, both laptops, and one Clang or libc++ build if you have one)

```
python tools/cue_ref.py --check
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/MainScene.scene -Frames 180 -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
build\Release\SupersonicHeadless.exe --scene tests/smoke/feedback_glue.scene --frames 120 --record C:\abs\glue.replay
build\Release\SupersonicHeadless.exe --scene tests/smoke/feedback_glue.scene --replay C:\abs\glue.replay
```

```
python3 tools/cue_ref.py --check
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay
```

Expect `cue_ref.py --check` to say the tables agree; the replay script to end with the round trip reproduced and both corrupted-checkpoint controls caught (the last, and tick 60); the other five pins the same way
(`PIN_TIMESTUTTER`, `PIN_RANDOMWALK`, `PIN_SIGNALDEMO`, `PIN_ANIMATIONDEMO`, `PIN_CAMERAFOLLOWDEMO` in `tools/check.sh`, with the sample plugin built beside the program); and the two `SupersonicHeadless` runs of the glue
scene to print `result=ok` and the same `hash=` as each other, which on the cloud is `75fd08f1d06f5122`. **What a failure means:** a pin that differs is a bug in the tick or an arithmetic difference on that compiler: bring
back the first tick where it differs (the `actual:` list the script prints). A glue hash that differs from the cloud's but agrees between your two runs is a platform difference in the effect's entities' state
(the lifetime script's counter is a float and is written once per tick: it should not differ) and is a finding, not a number to adopt.

### L3: How a varied cue sounds (EARS; a real audio backend on each machine: XAudio2 on Windows, ALSA or AAudio where you have them)

```
build\Release\SupersonicEngine.exe --scene tests/smoke/feedback_glue.scene
```

The scene is a flipbook of four cells that loops at six frames a second (a loop is 40 ticks, two thirds of a second): at its cell 1 it makes a `SparkBurst` effect (tick 10 of each loop) and at its cell 2 it plays the cue `tests/smoke/feedback_glue.cue` (tick 20) (the cue is `NoRepeat`, with
`ambient.wav` listed twice at weights 1 and 2, a volume between 0.5 and 0.9, a pitch between 0.85 and 1.15, and a cooldown of a quarter second). Let it run for a minute. **Listen for:** sounds that are the same clip
but never exactly the same loudness and pitch; no click or zipper where a sound starts at another pitch; no sound missing (one every two thirds of a second, the cooldown of a quarter second being shorter than the loop). Then copy the cue, list
two or three DIFFERENT clips of your own in it (the clips are paths, `Weight` is optional), point the scene's event at the copy and listen again for the clips alternating without the same one twice running and
without a clip that is never chosen. Close the window, run it a second time and listen to the first dozen sounds: they ARE expected to repeat the first run's order (the cue is started by a sprite event, whose variant is a function of the tick it fired on and the entity, which a second run reproduces, and the cue's `NoRepeat` memory follows the same sounds; a cue on an `AudioSource`, L6, is keyed by the frame and is NOT expected to repeat). That the second run repeats is the cloud's reading of a pure function (`test_feedback` holds the variant per tick at five frame cadences), not something it has heard: a second run that sounds different is a finding about a frame-keyed number reaching the sprite route. **What a failure means:** a click at a pitch change is the mixer's resampler (an S10 or S11 finding: say which backend); a silent cue with `Cue failed to load` in the Inspector is the path
(L6); the same clip every time with several different ones listed is the pick and a finding.

### L4: What an effect looks like, and the validation layers (both laptops; with and without the layers)

```
build\Release\SupersonicEngine.exe --hidden --no-audio --frames 20 --fixed-step --window 1280x720 --scene tests/smoke/feedback_glue.scene --screenshot C:\abs\glue_f20.png
build\Release\SupersonicEngine.exe --hidden --no-audio --frames 30 --fixed-step --window 1280x720 --scene tests/smoke/feedback_glue.scene --screenshot C:\abs\glue_f30.png
build\Release\SupersonicEngine.exe --hidden --no-audio --frames 36 --fixed-step --window 1280x720 --scene tests/smoke/feedback_glue.scene --screenshot C:\abs\glue_f36.png
```

(Run them as a packaged game, as `tools/fixtures.py` does, to get the game's picture rather than the editor viewport's: a `game.manifest` with `{"Game": true}` beside a copy of the executable and `GameScripts`, run from the repository root.)
With the validation layers on (the Vulkan SDK's, or a Debug build) expect `[Engine] Clean exit with validation active.` and no VUID. **What the cloud saw, so that you know what to compare with:** the scene is a one-metre cube at the origin
(the flipbook's carrier) and the effect is made AT it, so a spark starts inside the cube. On lavapipe at 640x360 frames 8 and 20 are the same picture (nothing of the burst outside the cube), and at frame 30 there are a few dozen
pixels, faint orange and red dots just above the cube's top edge, fewer at 36 and 44 as the sparks fade (`EndColor` is transparent red; a spark is 0.08 of a metre); each frame is the same picture on a second run. The `[Counts]` block of a
20-frame run reports 24 particles drawn. So expect a SUBTLE effect, not a spray. **Eyes:** does the burst read as sparks at 1280x720 and at your monitor's size, does it vanish when the particles have faded and not before, and is the
sample prefab too faint to be a useful sample (its look is a judgement the cloud cannot make; the numbers to change are in `assets/prefabs/SparkBurst.prefab`: `ParticleSize`, `VelocityRange`, `StartColor`)? Then run the repository's picture
gate where you have a recorded baseline: `python tools/fixtures.py check --require-validation --exe build\Release\SupersonicEngine.exe` and expect every fixture unchanged (this step moves no picture; a baseline for your GPU exists only
if you recorded one). **What a failure means:** a fixture picture that moved is a finding of its own, with `python tools/fixtures.py diff` showing where; a validation error naming a particle buffer is the emitter's storage (X6's) and not
the effect's; two runs of one frame that differ on a real GPU are a finding about the particles' stepping (they age by the dial's `worldDelta`, which is the frame's delta under `--fixed-step` while nothing stops or scales the world).

### L5: Hot-reload of `GameScripts` with the effect script running (Windows)

```
.\build\Release\SupersonicEngine.exe --scene assets/scenes/MainScene.scene
```

In the editor select an entity, add a Script and assign `EffectDemoScript` (parameters `interval` 30 ticks, `scale` 1, `life` 0, `red` -1 (no tint), `stopAt` 0), then press Play: a spark burst is made at the entity every
half second. With the engine running, in another terminal: `cmake --build build --config Release --target GameScripts`, twice. Expect the statistics panel's reload count to go up each time, no crash, the log to show
`[HotReload] loaded GameScripts ... with 24 script(s)`, and the bursts to keep coming. Then set `stopAt` to 90 (stop 90 ticks after the first) and press Play again: the effects stop emitting and their entities are
gone about a second later. **What a failure means:** a crash on reload is the plugin holding a pointer to the engine's effects block across the swap, which would be a bug in `MakeBlocks` (the block lives for the
pass); bursts that stop after a reload are a script state that did not survive (its state is hashed and is kept on the entity, so it should).

### L6: The Inspector's Cue field with a mouse (both laptops)

In the editor, with `tests/smoke/feedback_glue.scene` open: select any entity, Add Component > Audio Source and look at its Cue field, under Priority and above the Clip.

1. Type `tests/smoke/feedback_glue.cue` into Cue, press Enter (or click elsewhere: the field is applied then and not at every key, the Escape key giving the edit up) and press Play. Expect a sound a second or so later (the source plays the clip the cue chooses, at the cue's volume, and its own Clip is not played). Type a path that is not
   there: the source stops and shows `Cue failed to load, or has nothing it can play.` and a Retry Load button; create the file, press Retry Load: the sound starts.
2. Save the scene and open the file: the audio source has a `Cue` key; clear the field and save again: the key is gone. Ctrl+Z over each edit.
3. Type a path one key at a time, slowly, in Play with the log open: expect NO `No cue file at ...` line for the prefixes, one line at most after Enter, and one undo step for the whole edit. (A `.cue` renamed in the file system is NOT followed: it is not an asset-database kind and has no `.meta`, so the field keeps the old path and the source reports `Cue failed to load`; the first form of this step expected a rename to be followed, which the review pass found false.)

Expect each to behave as written, and selecting an audio source without touching anything to leave the editor's title without a `*`. **What a failure means:** a `*` after only selecting is a number the panel
rewrote; a Cue field that applies at every key (the Inspector's undo list growing a step per character, or `No cue file at ...` once per prefix in the log) is the path box's rule, which is Enter or leaving the box.

### L7: Magic Portals and Penumbra (the games)

Neither is on the cloud box. Move each game's engine pin to the tip of this branch and run its suites: Magic Portals (`1fc77be`) and Penumbra (`1a05128`); expect none moved. Both call `AudioEngine` directly and
neither uses the script ABI, so the feedback set should be invisible to them. **What a failure means:** a moved test is the most important finding of this document: say which suite and what it compared.

### L8: The pooling decision on the laptops (a number, not a pass)

```
cmake -B build-bench -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-bench --config Release --target spawn_bench
build-bench\tools\bench\Release\spawn_bench.exe
```

Expect the last block to print `Effects::Play + destroy` at a few microseconds and a few dozen allocations, the cost at 100 effects a second to be a small fraction of a millisecond, and the first block's line to say
that reuse is not 2x faster than instantiate and destroy. **What it means:** the cloud box's number was 5.8 microseconds and 34 allocations (a shared box; the ratio is far from 2). If a laptop reads an effect at
more than about 30 microseconds, or a pool's best case at 2x or more, the pooling question is open again and is a finding to report with the numbers, not a reason to build one on the spot.

## Outcome

(empty: to be filled in by the verifying agent, on a branch.)
