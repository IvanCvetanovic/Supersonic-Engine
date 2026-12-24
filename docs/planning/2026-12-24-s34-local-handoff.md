# Local verification handoff: audio debugging and profiling (S34), 24 December 2026

**For the agent asked to verify S34 on the owner's PC and laptops.** The work is [card S34](2026-11-27-plan/cards/S34.md) (its As built says where the code differs from the card), on branch `cloud/b3`.
The cloud box is Linux x64, GCC 13.3, no sound card and no display: it ran the headless engine, ALSA's `null` device and Xvfb. **No one has heard anything and no device backend but ALSA's null one has run.**
The rules of the earlier handoffs apply unchanged: a failing check is a finding and never a number to re-pin; run each executable once; record each machine's OS, CPU, sound device, compiler and SDK.

## What the cloud ran

- `test_mixer` (745 checks), `test_audio` (805), `test_gameruntime` (4119), `test_launchoptions` (6568), `tools/verify-no-audio.sh` (four legs and their stand-ins), eight planted faults
  ([2026-12-24-s34-mutants](2026-12-24-s34-mutants/README.md)), `tools/check.sh mingw` (syntax of the Windows branches, not a build).
- `test_audio --alsa-probe` against `pcm.!default { type null }`: backend alsa, 4848 callbacks, 0 underruns, latency 0.0 ms (a null device has no latency).
- The editor's SOUND section and the perf overlay were looked at in screenshots under Xvfb.
- On the final tip: the full ctest (107 of 107; `test_json`, `test_inputmap`, `test_savegame` and `test_hotreload` report Skipped there for want of a comma locale or because the box runs as root), `tools/check.sh` `docs`, `replay`, `headless`, `corpus`, `bench`, `frames`, `options` and `mingw`, all green, and a Clang 18 build of the touched suites. No sanitizer build in this lane.

## What to run

| # | Where | Command or action | Expect |
|---|---|---|---|
| L1 | PC, MSVC | Build the tip with `-DSUPERSONIC_WERROR=ON`; `test_audio`, `test_mixer`, `test_gameruntime`, `test_launchoptions` | No warning, 0 failures. The XAudio2 branch of `streamHealth` compiles for the first time |
| L2 | PC | `SupersonicEngine --frames 600 --scene assets/scenes/MainScene.scene --audio-stats` from the project root | `[Audio]` says `backend xaudio2`, 48000 Hz, 1 voice, `underruns 0`, latency in the tens of ms, a mix max far under 10 ms; the ambient sound plays without a click |
| L3 | PC, person | The editor on MainScene, press Play, Engine Statistics, the SOUND header | Open by itself once a sound has played; the two bars move with the sound; the voice and group tables are readable at the panel's default width. Say if it should be a panel of its own (card D2) |
| L4 | Linux laptop with a sound card | L2's command | `backend alsa`, underruns 0 while idle (some while a heavy scene loads is a finding to record), latency about 0.1 s |
| L5 | `ALSA_CONFIG_PATH` null probe, any Linux | `test_audio --alsa-probe` with a config holding `pcm.!default { type null }` | exit 0 and a block with `backend alsa` and callbacks above 0 (exit 77 if no device opens) |
| L6 | Android phone, a game build | Perf overlay on, play a sound, Share | The overlay and the report have the sound lines; callbacks grow between two reports. AAudio's own xrun count is not read (card D6) |
| L7 | Mac or iPhone | Build and run a game with the overlay on | It compiles (the CoreAudio counters have never been compiled) and callbacks grow |

## Not done, and why

- XAudio2's glitch count and latency and the AAudio and CoreAudio counters are written from the documentation and never built (no MSVC, NDK or Apple SDK here).
- AAudio's `getXRunCount` and burst size are not read (card D6).
- The perf log line's audio segment was seen in a throwaway packaged host on Xvfb, not in a game.

## Outcome

(to be written by the agent that runs this)
