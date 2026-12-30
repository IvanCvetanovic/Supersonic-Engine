# Local verification handoff: the audio voice core, a headless AudioEngine, a real listener and a spatial model (S10), 12 December 2026

**Read this first if you are the agent asked to verify S10 on the owner's PC and laptops, and the person at the keyboard for the steps that need ears and eyes.** It says what S10 changed, what the cloud session has and has not checked
(the Windows output device was WRITTEN AND NEVER BUILT; no one has heard any of it), and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents of this kind
(the shape is [2026-12-06-s35-local-handoff.md](2026-12-06-s35-local-handoff.md), [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)).
Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, **audio device and driver**, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S10](2026-11-27-plan/cards/S10.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 2, lane A, on `wave2/a` (base `0c09aac`): the engine's `AudioEngine` owns its `AudioMixer` on every platform;
a headless engine (`AudioEngineOptions`, `PumpHeadless`, the auto-pump, `--no-audio`); the mixer's voice core (128-frame ramps, volume groups, the id-ordered sum, the finish flag one block earlier, virtual voices); the voice
cap with priority stealing and the play status; **Windows mixed by `AudioMixer` with XAudio2 reduced to an output device with a feeder thread (written and not built)**; the primary `AudioListenerComponent` as the listener, world-space
poses, spatial blend, four rolloff models with a tail band, a planar mode (`AudioSystem::FindListener`, `ComputeSpatial`); the authored data (codec keys, an Audio Listener Inspector section, Add Component entries, a hierarchy
item); and `tools/verify-no-audio.sh`. **The code to verify** is the tip of that branch at which this file exists; the commits are in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md). This is a
dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s10`), and do not edit the sections above it.

## What S10 is, in the terms a game sees

- **Nothing a game calls changed its signature.** `AudioEngine::Play(path, volume, pitch, loop)` and the other voice calls are as they were; the new calls are additive (`Play(path, AudioPlayParams, AudioPlayStatus*)`,
  `SetMaxVoices`, `GetStats`, `SetGroupGain`, `GetGroupGain`, `DefineGroup`, `GroupByName`, `IsHeadless`, `PumpHeadless`, `PumpHeadlessFor`, `HeadlessFramesPumped`). The script ABI is untouched.
- **What a game can hear differently, on every platform:** a parameter change (volume, pan, a group's gain) now ramps over 128 frames (2.7 ms at 48 kHz) instead of stepping, which removes the click; a one-shot's `IsVoicePlaying`
  turns false one device block earlier (in the block that renders its last frame); more than **64 audible voices** at once makes the lowest-ranked one a fade-out (a one-shot) or a silent virtual voice (a loop), where there was
  no cap before; a looping legacy `Play` has priority 192 and a one-shot 128.
- **What a Windows game can hear differently:** the per-voice XAudio2 path is gone. One source voice is fed by the mixer, so the level of an UNPANNED voice is the mixer's constant-power -3 dB per side (Penumbra's
  `AudioOutEngine.hpp:20-23` already says its law does that), the resampler for a pitch change is the mixer's linear one, and the start latency is up to about 30 ms longer. `GetGroupGain` and `SetGroupGain` are real there now.
- **What a component game hears:** the listener is the primary `AudioListenerComponent` (else the scene's primary camera, where it was the first camera in pool order), a non-looping `AudioSourceComponent` plays once, and the
  last tenth before `maxDistance` fades out. **Neither live game uses an `AudioSourceComponent` or a listener** (both call `AudioEngine` directly), so what they feel is the Windows backend, the ramps, the groups and the cap.
- **A new launch flag, `--no-audio`:** the audio engine runs with no device, so a capture on a desk somebody is using is silent. A game's own `main` that parses the engine's `LaunchOptions` gets it for free; one with its own
  `RunKind` parser may have to ignore it (the card's open question).
- **Audio stays outside the state hash and the replay format.** No pinned value moved. No picture is drawn differently.

## What the cloud checked, and how far that goes

All of it GCC 13.3 on Linux, Release, `SUPERSONIC_WERROR=ON`, no sound card (a headless engine, and the ALSA backend that finds no device), lavapipe for the window. **Clang 18.1.3** built every target with `SUPERSONIC_WERROR` and no warning at the review pass's tip, and all 87 ctest entries pass (`test_hotreload` Skipped as root), with `test_mixer` 580, `test_audiospatial` 291, `test_audio` 367 and `test_activation` 268, the same counts as GCC; the logs are `/home/user/w2-evidence/S10/gates/final-clang-build.log` and `/home/user/w2-evidence/S10/gates/clang-ctest.log`.

- **Every suite passes**, among them `test_mixer` (580 checks), `test_audiospatial` (291, a new suite), `test_audio` (367), `test_activation` (268, no longer Skipped: its audio leg runs on a headless engine),
  `test_audiowake` (90), `test_audiostreamkeeper` (87), `test_launchoptions` (6532), `test_serialize` (1003) and `test_undo` (282); 87 ctest entries, `test_hotreload` Skipped only as root.
  Each new case failed first, on assertions, against stubs of the final signatures (`/home/user/w2-evidence/S10/red/`, kept outside git; the figures are in each UPGRADING entry's Verified line and in the card's As built).
- **Mutants and a statement-deletion sweep** ([2026-12-12-s10-mutants](2026-12-12-s10-mutants/README.md)): each defect put into the new code one at a time, in a scratch worktree, and the suites run; the survivors were answered with
  cases; the three that cannot be seen from outside (a defensive `!voice.dying`, a faded-out voice kept in memory, a ramp that overruns after 2^32 frames) are written down with their reasons, and the one wiring line no suite
  can reach (`--no-audio` read by the app) is held by `tools/verify-no-audio.sh`, which fails on the mutant that deletes it.
- **The headless engine renders what the mixer computes**: ramps, groups, stealing, virtual voices, the finish flag, the spatial model's numbers and the codec round trip are all numbers a suite compares, not sounds.
- **The pinned values did not move**: the eleven replay pins and every control of `tools/check.sh replay`, the 29-line simulation corpus against `/home/user/corpus-base-w1` (70 files identical), `physics_bench`'s seven checksums (the four held ones and `exact`, `casts` and `tiles`), `tools/check.sh docs`, `tools/check.sh frames` (which now runs `tools/verify-no-audio.sh`), Clang 18.1.3 with `SUPERSONIC_WERROR` (no warning; see the Clang line above for what ran) and ThreadSanitizer over the four audio suites (at the commit before the review pass).
- **The Windows branch's own lines compile** under `g++` and `clang++-18 -fsyntax-only -Wall -Wextra -Wpedantic -Werror -D_WIN32` against a stand-in `windows.h` and `xaudio2.h` I wrote from memory of the SDK
  (`/home/user/w2-evidence/S10/xa2stub/`, `win-syntax-check.sh`). It found a real defect: `std::min` after `windows.h` needs `NOMINMAX` on MSVC, now defined. It says nothing about the real headers.

## What the cloud could not check

- **Anything that makes a sound.** No machine here has a sound device. Whether the ramps are inaudible, whether stealing is noticed, whether an ambient fades out smoothly at `maxDistance`, which ear a source on the right
  plays in: all ears.
- **The Windows output device compiles nowhere.** `AudioEngine.cpp`'s `_WIN32` branch (an `IXAudio2VoiceCallback`, a 48 kHz 16-bit source voice, three 480-frame buffers, the feeder thread) was never given to MSVC or the real
  `xaudio2.h`. Expect compile errors on the first build (step 2) before anything else.
- **The Windows A/B, the 10-minute run and the start latency**, and whether the feeder thread's priority (`THREAD_PRIORITY_ABOVE_NORMAL`, unmeasured) is enough under load.
- **AAudio and CoreAudio edits** (the engine now owns the mixer and the backends only pull from it): never compiled; no NDK and no Xcode here. Each needs `-fsyntax-only` or its own build (step 11).
- **Both games against this branch**, and their **peak voice counts** (the default cap of 64 is a guess until they are read).
- **The editor's new Inspector sections and the hierarchy item** (`InspectorPanel.cpp`, `SceneHierarchyPanel.cpp`): compiled and used by no suite; the hierarchy item reuses the existing volume glyph.
- **MSVC and Apple compilers for the whole change**, **libc++**, **arm64**, a second CPU's numbers for `test_audiospatial` and `test_mixer`, and **ThreadSanitizer** over `test_mixer`
  (the cloud ran ThreadSanitizer over `test_mixer`, `test_audio`, `test_audiospatial` and `test_activation` on Linux: no report; the Windows feeder thread is not in it).
- **No device-loss recovery on Windows** (unplugging the device mid-run): unchanged from before; not tested before or now.

## What to run, in order

Each step has the command in a Git Bash form and a PowerShell form, an **Expect** line, and what a failure means.

### 1. The names, in both games (an agent, five minutes, before anything is built)

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(AudioEngineOptions|PumpHeadless|PumpHeadlessFor|HeadlessFramesPumped|IsHeadless|AutoPumps|AudioPlayParams|AudioPlayStatus|AudioStats|GetStats|SetMaxVoices|SetGroupGain|GetGroupGain|DefineGroup|GroupByName|AudioGroups|DescribeVoiceCapActivity|AudioListenerPose|AudioSpatialResult|FindListener|ComputeSpatial|AudioRolloff|ListenerSpace|noAudio|no-audio)\b" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.cmake' --include='CMakeLists.txt' | grep -v third_party
done
```
```powershell
foreach ($repo in "<the Magic Portals checkout>", "<the Penumbra checkout>") {
  Get-ChildItem -Recurse -Path $repo -Include *.cpp,*.hpp,*.h,*.cmake,CMakeLists.txt | Where-Object { $_.FullName -notmatch "third_party" } |
    Select-String -Pattern "\b(AudioEngineOptions|PumpHeadless|PumpHeadlessFor|HeadlessFramesPumped|IsHeadless|AutoPumps|AudioPlayParams|AudioPlayStatus|AudioStats|GetStats|SetMaxVoices|SetGroupGain|GetGroupGain|DefineGroup|GroupByName|AudioGroups|DescribeVoiceCapActivity|AudioListenerPose|AudioSpatialResult|FindListener|ComputeSpatial|AudioRolloff|ListenerSpace|noAudio|no-audio)\b"
}
```
**Expect:** nothing. (`GetStats` and `IsHeadless` are common names: a hit that is the game's own method is not a clash unless it is on a type the engine's header also declares.) **A failure means:** a game has its own symbol of
one of these names (a clash at the engine pin bump, to be renamed on the game's side), or already parses `--no-audio` for itself (then say which parser and which meaning).

### 2. Build and run every suite on MSVC, both configurations (the first time the Windows output device is compiled)

```bash
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
```powershell
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
**Expect:** no warning; `100% tests passed` of 87 entries in each configuration (`test_hotreload` Skipped only if the shell is elevated; `test_reporttext` Skipped without a JDK). No audio suite prints `NOT CHECKED` for a
missing output device any more: their voice legs run on a headless engine (S10 steps 1 and 2) and are counted; the only audio program that says it is `test_audio --play`, exit 77, in step 4.
**A failure means:** the first compile error or warning is the finding, and the likeliest ones are all in the `_WIN32` branch of `src/core/AudioEngine.cpp`, which no compiler has seen: (a) `IXAudio2VoiceCallback`'s methods
(`OnVoiceProcessingPassStart(UINT32)`, `OnBufferEnd(void*)` and the six others: a wrong signature or a missing `STDMETHOD_` is a "pure virtual" error); (b) `IXAudio2SourceVoice::GetState`'s flag argument
(`XAUDIO2_VOICE_NOSAMPLESPLAYED`, which older SDKs lack: the fallback is to call it with 0); (c) `XAUDIO2_BUFFER`'s fields and `Submit` (`pAudioData`, `AudioBytes`, `pContext`); (d) C4100 unreferenced parameters in
the callback's empty methods under `/WX`; (e) `THREAD_PRIORITY_ABOVE_NORMAL` and `SetThreadPriority` (`<windows.h>`); (f) `NOMINMAX` (already defined before the include in this file; a `std::min` error in another file that
includes the header afterwards is a different finding). A test that fails only on MSVC (a float formatting, a `%zu`, a path separator in `test_audio`) is the next likeliest.

### 3. The numbers to compare on every machine

```bash
for t in test_mixer test_audiospatial test_audio test_activation test_serialize test_undo; do build-msvc/tests/Release/$t.exe | tail -1; done
```
```powershell
foreach ($t in "test_mixer","test_audiospatial","test_audio","test_activation","test_serialize","test_undo") { & "build-msvc\tests\Release\$t.exe" | Select-Object -Last 1 }
```
**Expect** (the cloud's lines at the review pass of 13 December; GCC 13.3 prints these, and Clang 18.1.3 printed the same counts at the review pass's tip, see the Clang line above): `test_mixer: 580 checks, 0 failures`, `test_audiospatial: 291 checks, 0 failures`, `test_audio: 367 checks, 0 failures`, `test_activation: 268 checks, 0 failures`,
`test_serialize: 1003 checks, 0 failures`, `test_undo: 282 checks, 0 failures`. Run from the repository root. **A failure means:** a count that differs and no failure line is a case that did not run on this machine (a
guard, a skipped group; read its `NOT CHECKED` lines); a failure line is a finding with its file and line. `test_mixer`'s sums are compared to the tolerances the suite states: a failure there on MSVC is a floating-point finding (the cloud builds the mixer with `-ffp-contract=off`; MSVC's nearest setting is `/fp:precise`, which is a guess about the cause, not a measurement) and is not a number to loosen.

### 4. The Windows A/B: the old per-voice backend against the new output device (an agent with a loopback recorder, then ears)

You need a tree whose Windows backend has been BUILT, which is `0c09aac` (the base of this branch) and nothing later: steps 1 to 4 of S10 edited the engine's `_WIN32` branch too, and no compiler has seen those edits, so a tree
of `1aa0804` or any commit before step 5 is not a baseline. `0c09aac` has no `--play` mode and none of the API `test_audio --play` uses (`AudioPlayParams`, `AudioStats`, `IsHeadless`), so build
[`2026-12-12-s10-old-play.cpp`](2026-12-12-s10-old-play.cpp), the same program written against the old API (`Play(path, loop, volume, pitch)` and, for a pan, `SetVoiceParameters`), in that tree:
```bash
git worktree add ../s10-old 0c09aac
cp docs/planning/2026-12-12-s10-old-play.cpp ../s10-old/tests/old_play.cpp
printf '\nadd_executable(old_play old_play.cpp)\ntarget_link_libraries(old_play PRIVATE SupersonicCore)\n' >> ../s10-old/tests/CMakeLists.txt
cmake -B ../s10-old/build -S ../s10-old -G "Visual Studio 17 2022" -A x64 && cmake --build ../s10-old/build --config Release --target old_play --parallel
```
(In PowerShell write the two `add_executable` lines into `tests\CMakeLists.txt` with `Add-Content`; do not commit that edit in the old tree.) Its usage is `old_play <file> <seconds> [pan] [loop]`; **it was syntax-checked and its target
configured against `0c09aac` on Linux, and never built or run there (it needs the Windows backend), so a compile error in it is a finding about the file, not about the A/B.** Use a **mono** 16-bit WAV (the repository's `assets/audio/ambient.wav`, 44.1 kHz) and a **stereo** 16-bit WAV (any music file from a game's assets).
Record what the device plays with a loopback recorder (Audacity's Windows WASAPI loopback, or `ffmpeg -f dshow`), 5 seconds each, system volume and the device's enhancements fixed, the same device for both.

```bash
# old backend, then new (in each worktree's own Release folder), mono then stereo, pan 0, unlooped:
../s10-old/build/tests/Release/old_play.exe assets/audio/ambient.wav 5
build-msvc/tests/Release/test_audio.exe --play assets/audio/ambient.wav 5
# the same with a stereo file, then pan -1 and pan 1 on the new one:
build-msvc/tests/Release/test_audio.exe --play <stereo.wav> 5 -1
build-msvc/tests/Release/test_audio.exe --play <stereo.wav> 5 1
```
```powershell
..\s10-old\build\tests\Release\old_play.exe assets\audio\ambient.wav 5
build-msvc\tests\Release\test_audio.exe --play assets\audio\ambient.wav 5
build-msvc\tests\Release\test_audio.exe --play <stereo.wav> 5 -1
build-msvc\tests\Release\test_audio.exe --play <stereo.wav> 5 1
```
Measure from the recordings: the RMS of the steady part of each (`ffmpeg -i rec.wav -af astats -f null -` prints it per channel), the time from process start to the first non-silent sample, and the left/right RMS at pans -1 and 1.
**Expect:** exit 0 for each (exit 77 is NOT CHECKED: no output device; 1 is a refusal, whose status the line prints; 2 a command-line error); the new output is **3 dB quieter at the centre than the old one** if the old path
played an unpanned voice at unity (the card expected that for a stereo clip and the mixer's law is constant-power for both), or equal if the old one was constant-power too; the new start is up to about 30 ms later; pan -1
puts the sound in the LEFT channel only and pan 1 in the RIGHT only. **A failure means:** a level difference other than 0 or 3 dB is a finding about what XAudio2's default routing does; and **the centre level is the
owner's decision, which this step only gives numbers for**: record both RMS values and the difference, and do not change the mixer to match. If the owner decides the old level is wanted, the change is one constant in `AudioMixer`'s
pan law and a new entry in UPGRADING.md (its Switch line for step 5 says `git revert` of that commit restores the old path).

### 5. The 10-minute run, and the same under load (an agent, ten minutes of waiting each)

```bash
build-msvc/tests/Release/test_audio.exe --play assets/audio/ambient.wav 600 0 loop 2>&1 | tee ../s10-10min.log
grep -nE "output ran dry [0-9]+ time" ../s10-10min.log
```
```powershell
build-msvc\tests\Release\test_audio.exe --play assets\audio\ambient.wav 600 0 loop 2>&1 | Tee-Object ..\s10-10min.log
Select-String -Path ..\s10-10min.log -Pattern "output ran dry \d+ time"
```
Then once more while every core is busy (a compile of the engine in another terminal, `cmake --build build-msvc --config Release --parallel`, is enough).
**Expect:** the log has `XAudio2 output device ready (48000 Hz, N channel(s), 3 x 480 frames).` and **no `The XAudio2 output ran dry N time(s)` line**, and the run ends `played ...` with exit 0; by ear no dropouts. Under load a
few `ran dry` counts are information (write the number and the load), a count in the hundreds is a finding. **A failure means:** the feeder thread is too late for 30 ms of buffers: the three numbers to try are the buffer count (3),
the buffer length (480 frames) and the thread's priority (`THREAD_PRIORITY_ABOVE_NORMAL`, never measured), each a named constant in the `_WIN32` branch.

### 6. The peak voice count of each game (an agent, once per game, on one laptop)

Run each game for a few minutes of busy play with a one-line change in the game's own layer: at its end (or every few seconds) log `engine.GetStats().peakVoices`, `.stolen` and `.refused`
(`DescribeVoiceCapActivity(stats)` makes the sentence the engine logs itself when the cap ever acted: the engine also writes it once at its destruction, so the end of the run already says it).
**Expect:** a peak well under 64 in both games (Penumbra keeps one voice per file; Magic Portals' one-shots are fire-and-forget); `stolen` and `refused` 0. **A failure means:** a peak near or over 64 means the default cap
reaches the game: the decision is the owner's (`SetMaxVoices(256)`, or a lower priority for the long sounds); write the number and which scene.

### 7. Both games' suites against this branch as the engine pin (an agent)

Point each game at this branch as its engine and run its suites, once with a build that has an `AudioEngine` on a machine with no device. The audio suites of the two games are `test_pn_audio` (Penumbra) and
`test_mp_sounds` and `test_mp_layer` (Magic Portals); read the others for what they run.
**Expect:** no golden moves: neither game's tests reference the new names, and every changed engine path is entered only through the unchanged signatures. **A failure means:** which test, which assertion, and whether it
reads the id of a refused `Play` (a refusal now carries a status, and a loop the cap silences returns a valid id), an `IsVoicePlaying` that flipped a block earlier, or a Windows-only level.

### 8. Ears: no clicks, stealing, the ambient at the edge, left and right (a person, ONE session, headphones, on each laptop)

Use the editor with a scene that has an `AudioSource` on a cube and an `AudioListener` on the camera (Add Component, Audio Listener), a stereo music loop and a short effect.
1. **No clicks:** while the loop plays, drag the source's volume, then a group's gain if the game exposes one; step the volume 0 to 1 and back. **Expect:** no click or zipper noise at the change.
2. **Stealing:** with `SetMaxVoices(4)` (a test script or a layer's `OnAttach`) fire a short effect ten times a second. **Expect:** no pop; the oldest quiet effect fades out, the newest is heard; a loop that was demoted comes back
   when a slot frees and does not restart from the top.
3. **The edge:** put a looping ambient on a source with `maxDistance` 20 and walk the camera from 5 to 25 away. **Expect:** it fades smoothly to nothing at 20 (the last tenth is a tail band), with no step at 18 or at 20.
4. **Left and right:** a source to the listener's RIGHT is heard in the right ear (`spatialBlend` 1); at blend 0 it is centre whatever the position; with the listener `Space` XY (a 2D game) a source above the listener's plane
   at a different z is not quieter by the z distance.
5. **A live edit (added by the review pass of 13 December):** with a loop playing from a source in the Sfx group, change its **Group** in the Inspector to Music and back, with the Music group's gain at 0 and then at 1
   (`SetGroupGain` from a layer or script; the editor has no group gain slider). **Expect:** the sound goes quiet over about 3 ms and returns, with no click; toggling **Looping** off on a playing loop lets it end at the end
   of the clip, and **Priority** raised past a newcomer's keeps the voice when the cap (`SetMaxVoices(1)`) is full.
6. **A source placed and switched on in one frame:** a pooled one-shot placed beside the listener and switched on in the same frame is heard at its own volume from its first frame, not silent for a frame. **Expect:** no
   missing attack, and none at full volume from far away either.
**A failure means:** which of the six, the scene, the numbers in the Inspector, and the device; a click on a change that ramps over 128 frames is a finding about the ramp or the device's own processing.

### 9. The editor's new sections (a person, on EACH laptop, five minutes)

Select an entity with an `AudioSource`: the Inspector shows **Spatial Blend, Rolloff (Inverse, Linear, Logarithmic, None), Rolloff Factor, Group and Priority**; select an entity with an `AudioListener`: **Primary, Space
(3D, XY, XZ)**; the Add Component menu lists Audio Listener; the hierarchy's Create menu has **Create Audio Listener** with the existing volume glyph (the icon font has no listener glyph; the glyph is reused, not new).
Edit **Looping, Group and Priority while the sound plays** (the review pass of 13 December made them reach the playing voice; the Priority hint now says the cap is decided when a sound starts).
Undo and redo each field (Ctrl+Z, Ctrl+Y), save and reload the scene, copy and paste the entity. **Expect:** every field round-trips and undoes; a scene saved with all defaults has none of the new keys in it (open the `.scene`
in a text editor: `SpatialBlend`, `Rolloff`, `RolloffFactor`, `Group`, `Priority` and `Space` appear only for values that are not the default). **A failure means:** a field that does not undo (the Inspector's edit is not
on the undo stack) or a key in a default scene is a finding with the entity's JSON; a glyph that draws as a box is the font subset (do not regenerate it in this step).

### 10. `--no-audio` on the real engine, with ears (an agent and a person, five minutes, on each laptop)

```bash
build/Release/SupersonicEngine.exe --hidden --frames 300 --fixed-step --scene assets/scenes/MainScene.scene --no-audio
tools/verify-no-audio.sh --exe build/Release/SupersonicEngine.exe        # Git Bash
```
```powershell
build\Release\SupersonicEngine.exe --hidden --frames 300 --fixed-step --scene assets\scenes\MainScene.scene --no-audio
bash tools/verify-no-audio.sh --exe build/Release/SupersonicEngine.exe        # Git Bash is required: the script is bash
```
**Expect:** the first prints `[AudioEngine] headless (no device).`, exits 0, and a scene that plays a sound (use one that does) is silent; the same command without `--no-audio` plays it aloud; `verify-no-audio.sh` ends
`verify-no-audio: held` (on Windows with a display it needs no xvfb; with no way to open a window it says NOT CHECKED and exits 77). **A failure means:** the flag was parsed and not used (the line
`audioOptions.headless = options.noAudio;` in `SupersonicApp`'s constructor), or the engine said it was headless and still opened a device.

### 11. The Android and Apple edits, compiled (an agent with the NDK; an agent with Xcode)

The AAudio and CoreAudio branches of `src/core/AudioEngine.cpp` were edited so that the engine owns the mixer and the backend only pulls from it (the hunks at the `kAAudioChannels` constants, the stream callback's call,
`coreAudioError` and the CoreAudio `Impl`). Nothing was compiled.
```bash
$NDK/toolchains/llvm/prebuilt/<host>/bin/clang++ --target=aarch64-linux-android29 -std=c++20 -fsyntax-only -Wall -Wextra -Isrc -Ithird_party/entt/src -Ithird_party/glm src/core/AudioEngine.cpp
xcrun clang++ -std=c++20 -fsyntax-only -Wall -Wextra -Isrc -Ithird_party/entt/src -Ithird_party/glm src/core/AudioEngine.cpp   # macOS; or build the Apple game
```
```powershell
& "$env:ANDROID_NDK_HOME\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android29 -std=c++20 -fsyntax-only -Wall -Wextra -Isrc -Ithird_party/entt/src -Ithird_party/glm src/core/AudioEngine.cpp
```
**Expect:** no error and no warning (the include paths are the ones the game's build uses: take them from its compile database if these are not right). **A failure means:** the first diagnostic is the finding; the likeliest is a member
the backend used to have (its own mixer pointer) that the engine now owns.

### 12. A second CPU, and ThreadSanitizer (an agent)

```bash
build-msvc/tests/Release/test_audiospatial.exe | tail -1          # the numbers of step 3, on a different CPU than the cloud's
SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay                # the eleven pins and every control; no audio value is in any of them
tools/check.sh tsan                                               # Linux or macOS only: test_mixer and test_audio are in its list
```
```powershell
build-msvc\tests\Release\test_audiospatial.exe | Select-Object -Last 1
bash tools/check.sh replay
```
**Expect:** `235 checks, 0 failures`; every replay pin as recorded (MainScene `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, and the others in `tools/check.sh`); no data race reported. **A failure
means:** a pin that moved is a bug in S10 (audio is outside the hash: nothing in this change should reach it) and never a value to re-pin; a race in `test_mixer` is the mixer's own mutex (`AudioMixer::m_mutex`) and the thread that
pulls from it (the feeder, ALSA or AAudio thread).

### 13. The list of Wave 0, Wave 1 and Wave 2 handoffs still open

The queue file `docs/planning/2026-12-05-local-testing-queue.md` lists them; S10's rows below are renumbered into its Section 8 by whoever appends them. S11 (the positional one-shot) is planned to call S10's
`ComputeSpatial` and will add its own handoff.

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect); Section 8 of the queue says each wave appends its rows as W2.nn, so the numbers below
are S10's own and are renumbered there.

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S10.01 | Both games grepped for the new names and for `--no-audio` | both | agent | nothing |
| S10.02 | Build and run every suite, MSVC, Debug and Release (the first compile of the XAudio2 output device) | both | agent | 87 entries; zero warnings; the first error is a finding |
| S10.03 | The numbers: `test_mixer` 580, `test_audiospatial` 291, `test_audio` 367, `test_activation` 268, `test_serialize` 1003, `test_undo` 282 | both | agent | the cloud's lines in step 3 |
| S10.04 | The Windows A/B at pan 0 (mono and stereo), pans -1 and 1, and the start latency, old backend against new | both | agent with a loopback recorder | 0 or 3 dB at the centre (the owner decides); pan puts the sound in one ear |
| S10.05 | The 10-minute looping run, quiet and under load | both | agent | no `ran dry` line when quiet |
| S10.06 | Each game's peak voice count | one | agent | well under 64, `stolen` and `refused` 0 |
| S10.07 | Both games' suites against this branch as the engine pin | both | agent | no golden moves |
| S10.08 | Ears: no clicks, stealing, the ambient at `maxDistance`, left and right | one | ears, headphones | step 8's Expect |
| S10.09 | The editor's new sections, Add Component, the hierarchy item, undo and a default scene's keys | both | eyes | step 9's Expect |
| S10.10 | `--no-audio` on the real engine, by ear, and `tools/verify-no-audio.sh` | both | agent and ears | silent with the flag, `verify-no-audio: held` |
| S10.11 | AAudio and CoreAudio edits: NDK and Xcode `-fsyntax-only` | one each | agent | no diagnostics |
| S10.12 | A second CPU's `test_audiospatial`, `tools/check.sh replay`, `tools/check.sh tsan` | one | agent | 235 checks; the pins as recorded; no race |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)
