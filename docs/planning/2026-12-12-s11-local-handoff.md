# Local verification handoff: the voice transport, the audio ledger, the script audio block and more formats (S11), 12 December 2026

**Read this first if you are the agent asked to verify S11 on the owner's PC and laptops, and the person at the keyboard for the steps that need ears.** It says what S11 changed, what the cloud session has and has not checked
(nothing was heard; the Windows build of any of it, MSVC included, was WRITTEN AND NEVER BUILT), and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents
of this kind ([2026-12-12-s10-local-handoff.md](2026-12-12-s10-local-handoff.md) is the nearest, and [2026-12-06-s35-local-handoff.md](2026-12-06-s35-local-handoff.md), [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md)
and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) before it). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved
value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, **audio device and driver**, compiler, CMake and SDK
versions; report on a branch, not `main`.

The work is [card S11](2026-11-27-plan/cards/S11.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 2, lane A, on `wave2/a` (base `0c09aac`; S10 first, then S11 on its tip `7afa92a`): the voice transport in
`AudioMixer` for every platform (pause, resume, seek, a live loop flag, loop points, sample-accurate fades, a scheduled start, position and duration, `Finished`/`Looped`/`FadeDone` events, group pause, a group's gain over a time);
the engine's calls for them and `SetSimulationPaused`; the **audio ledger** (`AudioLedger`, `AudioClipInfo`): handles from a counter and `isPlaying`/`wasFinished` answered from the tick clock, never the device, folded into
`StateHash::Compute` only once it is used; the **script audio block** (`SupersonicScriptAudio`, `ctx->audio`, ABI **14.9**) and the sample plugin's `AudioDemoScript`; the positional one-shot that makes no
entity; and formats: FLAC through `dr_flac`, 24-bit WAV, and the loop a WAV's `smpl` chunk or an Ogg's `LOOPSTART`/`LOOPLENGTH` tags carry. **Not built, on purpose: card step 8 (Windows MP3 through `dr_mp3`; it waits for the
measurement in step 4 below) and card step 9 (streaming and preload; nothing of it exists, and no `stream` field was added).** The commits are in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md).
This is a dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s11`), and do not edit the sections above it.

**Review pass, 13 December 2026.** An independent review of the first version of this document found 23 things; the real ones are fixed on the same branch and this document is corrected where it was wrong (the card's As built has the
list). What it changes for you: **a Windows MP3's LENGTH is now measured with `dr_mp3` too** (`AudioClip::LoadMp3Portable`, `LoadForLength`; what PLAYS is still Media Foundation), so step 2 now includes the first MSVC compile of that code
and of `readWholeFile`'s UTF-8 path; **`test_audio` and `test_audiotransport` print more** (steps 3 and 4); **step 5's labels were wrong** (they are the Inspector's real ones now); the ledger's own **hash is pinned** at ten places
(step 11); and **steps 14 and 15 are new** (the audio thread, and a reset's effect on a real device). The pins, the corpus and `physics_bench` did not move.

**30 December 2026: card step 8 is built** (the owner chose one decoder). Where this document says that what PLAYS on Windows is Media Foundation's, or that step 4 decides step 8, it no longer holds:
`AudioClip::LoadMp3` is `dr_mp3` on every platform and Media Foundation is `LoadMp3System`. `LoadMp3Portable` and `LoadForLength` (S11.16) are gone. `test_audio --mp3-dir` still compares the two decoders
on Windows: its first figures are now the engine's, and the `Media Foundation` columns are what Windows played before. WINDOWS.md says what to run.

## What S11 is, in the terms a game sees

- **Nothing a game calls changed its signature.** Every new call is additive: on `AudioEngine`, `PauseVoice`, `ResumeVoice`, `IsVoicePaused`, `SeekVoice`, `SetVoiceLoop`, `SetVoiceLoopPoints`, `FadeVoice`,
  `StopVoiceWithFade`, `VoicePositionSeconds`, `VoiceDurationSeconds`, `PollEvents`, `SetGroupGain(group, gain, seconds)`, `SetGroupPaused`, `IsGroupPaused`, `SetSimulationPaused`,
  `SetGroupPausesWithSimulation`, `GroupPausesWithSimulation`; on `AudioPlayParams`, `startDelaySeconds`, `startOffsetSeconds` and `fadeInSeconds`; `AudioStats::eventsDropped`; on `AudioClip`, `loopStartFrame`,
  `loopEndFrame`, `frames()`, `hasLoopPoints()` and `LoadFlac`; `AudioClipInfo`, `AudioLedger`, `AudioHandle`; the ABI's `SupersonicScriptAudio` and its `SUPERSONIC_AUDIO_GROUP_*` constants.
- **What a game can hear differently, on every platform:** a clip that carries a loop marker (a WAV exported with a sampler's `smpl` chunk, an Ogg tagged `LOOPSTART`) now loops inside it where it looped the whole
  file; a `.flac` and a 24-bit WAV load where they did not. Nothing else in a file with no marker moves by one byte. **Neither live game ships a marker or a FLAC that anyone knows of** (neither repository was on the
  cloud machine): that is step 1's and step 9's to confirm.
- **What the editor does differently:** with the simulation stopped (Edit, or Pause) the groups Sfx, Voice, Ambient and every group a game defines are PAUSED (fade to silence over 20 ms, freeze); Master, Music and Ui
  carry on. A packaged game is always in Play and is never paused by this. That call is made by `SupersonicApp` each frame and no suite can run it: step 5.
- **What a script gets:** `ctx->audio`, eleven calls answered from the simulation's own tick clock, so a script may branch on `wasFinished` and a recording of it replays on a machine with no sound card. **The number
  14.9 stands**: the other two Wave 2 lanes took 14.10 and 14.11 on their branches and the Wave 2 merge kept all three. A plugin must be rebuilt against the header (the context is 160 bytes on a 64-bit build, was 152).
- **What changed in a hash:** nothing, until a script plays a sound (the ledger folds into the state hash only once a `play`, `playAt` or `setGroupVolume` has been made, and no pinned scene does). Neither live game
  calls the block.
- **A defect the closing mutation pass found in the card's own code, fixed:** a voice the player had PAUSED and that the voice cap then took the place of was let out of its pause by the take and heard at full level for
  the 128 frames of its fade-out. Held by `testAPausedVoiceTheCapTakesFromStaysSilentWhileItFadesOut`; unreleased code, so no game met it.
- **What the review pass of 13 December changed a game could notice** (UPGRADING's "S11, review pass"): a reset (a scene load, Stop, a recording's start, a rewind) now STOPS the ledger's voices at once when an engine is attached
  (it used to leave them for an `AudioSystem::Update` that the editor's Stop never runs) and gives a group's gain back to the gain the GAME had, not to 1; a clip a game made (`AddClip`) keeps its length in the ledger across an unload;
  an MP3's length for the ledger is `dr_mp3`'s on every platform; the ledger makes no NaN or negative zero; and a damaged Ogg comment header is refused where it crashed (a patch in vendored `stb_vorbis`).

## What the cloud checked, and how far that goes

All of it GCC 13.3 on Linux, Release, `SUPERSONIC_WERROR=ON`, no sound card (a headless engine pumped by hand; the ALSA backend finds no device), lavapipe for the window. **Clang 18.1.3** built every target with
`SUPERSONIC_WERROR` and ran the suites this card touches with the same counts (see the tracker row for the tip it was run at).

- **Every suite passes**, among them `test_audiotransport` (new, 1567 checks after the review pass), `test_audio` (730 from the repository root, 727 from the build folder: three checks depend on the working directory), `test_mixer` (640),
  `test_audiospatial` (291), `test_activation` (268), `test_scriptabi` (821), `test_scripts` (262) and `test_simdriver` (1884); 88 ctest entries, `test_hotreload` Skipped as root, `test_device` and `test_gpupass`
  Skipped in a plain `ctest`. Each new case failed first, on assertions, against stubs with the final signatures (`/home/user/w2-evidence/S11/red/`, kept outside git; the figures are in each UPGRADING entry's Verified line
  and the card's As built). The cases of the closing pass were each shown to fail under the defect they were written for.
- **The review pass's own mutants and sweep** ([2026-12-13-s11-review-mutants](2026-12-13-s11-review-mutants/README.md)): the fixes were broken on purpose again, one defect at a time, and the statements the pass added were deleted one at a time;
  what survived is written there with its reason. The mixer's threading case was also run under ThreadSanitizer with a `lock_guard` deleted from each call it now makes (the same README), which a Release run cannot see.
- **Mutants and a statement-deletion sweep** ([2026-12-12-s11-mutants](2026-12-12-s11-mutants/README.md)): 286 defects made on purpose in the new code, one at a time, in a scratch worktree, with the suites run in stages. The
  first complete run caught 219 and left 67 alive: one was a real defect in the code (above), 50 more got cases, and the other 16 are written down with the reason each is equivalent, unreachable or held by something else (one, K09, is step 5
  below: the one line of `SupersonicApp` no suite can construct). The statement-deletion sweep over the 492 statements S11 added or changed caught 389 on its first pass and 59 of the 100 survivors on its second (45 more cases); the other 41 are
  written down, each with its reason (35 equivalent, 4 unreachable, 2 unobservable), in the same README.
- **The pinned values did not move:** the eleven replay pins and every control of `tools/check.sh replay` (which now runs the ledger's tick hook), the 29-line simulation corpus against `/home/user/corpus-base-w1`
  (`trace`, `recording.replay` and `exit` identical), `physics_bench`'s four held checksums, `kCanonical` and the random generator's goldens, `tools/check.sh docs` (the tick's twenty step names held to the driver with
  the ledger's hook in its block) and `tools/check.sh options`.
- **The decoders were fuzzed** under AddressSanitizer and UndefinedBehaviorSanitizer by a scratch driver (6000 damaged FLACs, 2000 ID3-prefixed ones, 4000 damaged WAVs with `smpl` chunks, 40000 random tag and chunk
  bodies): clean once `-fwrapv` is on the `dr_flac` translation unit (without it UBSan reports a signed overflow in vendored `dr_flac.h` on a damaged stream; upstream annotates that for Clang only).
- **`tests/audio_listen_host.cpp` ran headless** and printed its lines in order (pause and resume stand still and come back, the fades, the loop points, a stop that ends in `Finished`): that shows the program does what
  it says, and nothing was heard.

## What the cloud could not check

- **Anything that makes a sound.** No machine here has a sound device. That a pause and a resume do not click, that a seek is the only audible cut, that the equal-power fade sounds even, that a FLAC and its WAV twin
  play at the same level, that a loop with an intro loops where the file says: ears (steps 5 to 7).
- **MSVC, over the whole of S11.** The mixer, the ledger, the clip-length service, the FLAC decoder, the 24-bit and `smpl` readers, the script block and `DrFlacImplementation.cpp` are plain C++ that no MSVC has compiled
  (step 2). **What PLAYS a Windows MP3 is untouched** (Media Foundation, as before), but since the review pass the ledger MEASURES one with `dr_mp3` on Windows too: `AudioClip::LoadMp3Portable`, `LoadForLength`, `LoadMatchesLoadForLength`
  and the UTF-8 path `readWholeFile` opens on Windows (`MultiByteToWideChar` and a wide `std::filesystem::path`) were WRITTEN AND NEVER COMPILED on Windows, and `testAnMp3IsMeasuredByDrMp3OnEveryPlatformWhateverPlaysIt`'s `_WIN32`
  branch has never run (it prints Media Foundation's frame count for the stereo fixture: step 4). The other Windows path S11 changed is the mixer's own, which S10 had already moved there.
- **Whether `dr_flac` is happy on MSVC and on Apple Clang with the flags the build gives it.** `-fwrapv` is added to that one unit on every compiler but MSVC; MSVC has no equivalent and no UBSan to ask. Step 2.
- **The Windows `test_audio --mp3-dir` measurement** (Media Foundation against `dr_mp3` over each game's own MP3s): the number that decides whether card step 8 lands. Step 4.
- **The editor's Pause with a scene that plays sound** (`SupersonicApp`'s one call of `SetSimulationPaused`): the one line of S11 that no suite can reach. Step 5.
- **Both games** against this branch (their suites; a grep for the new names; whether either ships a loop marker or a FLAC). Steps 1 and 9.
- **A plugin built by a game against the 14.9 header** (the context grew by a pointer) and `test_hotreload` as a non-root user (it is Skipped as root, which is what the cloud is). Step 8.
- **Android and Apple builds** of the files S11 touched (no NDK, no Xcode here): `-fsyntax-only` passes in step 10. libc++, arm64 and a second CPU's numbers.
- **Streaming and preload** (card step 9): not implemented, so nothing to verify, and the card's own list for it (a streamed voice bit-identical to the whole-decoded clip, an underrun that is silence and never a
  wait) remains open.
- **An underrun, a device unplugged, and any timing of the audio thread.** (The first version of this line said "nothing of S11 runs on it that S10 did not", which is wrong: the transport, that is pause and resume ramps, seeks, fades, loop points,
  the scheduled start and the voice events, all run INSIDE `AudioMixer::Mix`, on the audio thread, under the mixer's mutex.) The cloud held it with a threading case that makes every locked call while a second thread mixes, and with
  ThreadSanitizer (README of the review mutants); it has no device, so no real callback thread, no underrun and no device that was unplugged have been seen. Step 14.

## What to run, in order

Each step has the command in a Git Bash form and a PowerShell form, an **Expect** line, and what a failure means.

### 1. The names, in both games (an agent, five minutes, before anything is built)

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(AudioHandle|AudioLedger|AudioClipInfo|AudioEventKind|AudioEvent|FadeShape|PauseVoice|ResumeVoice|IsVoicePaused|SeekVoice|SetVoiceLoop|SetVoiceLoopPoints|FadeVoice|StopVoiceWithFade|VoicePositionSeconds|VoiceDurationSeconds|PollEvents|SetGroupPaused|IsGroupPaused|SetSimulationPaused|SetGroupPausesWithSimulation|GroupPausesWithSimulation|startDelaySeconds|startOffsetSeconds|fadeInSeconds|eventsDropped|SupersonicScriptAudio|loopStartFrame|loopEndFrame|hasLoopPoints|AudioLoopPoints|LoadFlac|DecodeFlac|FlacPcm|drflac_[a-z_0-9]+|DR_FLAC_[A-Z_]+)\b" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.c' --include='*.cmake' --include='CMakeLists.txt' | grep -v "third_party/dr_libs/dr_flac.h"
done
# and what each ships: a FLAC, a 24-bit WAV, a WAV with a smpl chunk, an Ogg with loop tags
find <each game's assets> -iname '*.flac'
```
```powershell
$names = '\b(AudioHandle|AudioLedger|AudioClipInfo|AudioEventKind|AudioEvent|FadeShape|PauseVoice|ResumeVoice|IsVoicePaused|SeekVoice|SetVoiceLoop|SetVoiceLoopPoints|FadeVoice|StopVoiceWithFade|VoicePositionSeconds|VoiceDurationSeconds|PollEvents|SetGroupPaused|IsGroupPaused|SetSimulationPaused|SetGroupPausesWithSimulation|GroupPausesWithSimulation|startDelaySeconds|startOffsetSeconds|fadeInSeconds|eventsDropped|SupersonicScriptAudio|loopStartFrame|loopEndFrame|hasLoopPoints|AudioLoopPoints|LoadFlac|DecodeFlac|FlacPcm|drflac_[a-z_0-9]+|DR_FLAC_[A-Z_]+)\b'
foreach ($repo in "<the Magic Portals checkout>", "<the Penumbra checkout>") {
  Get-ChildItem -Recurse -Path $repo -Include *.cpp,*.hpp,*.h,*.c,*.cmake,CMakeLists.txt | Where-Object { $_.FullName -notmatch "dr_flac.h" } | Select-String -Pattern $names
  Get-ChildItem -Recurse -Path $repo -Filter *.flac
}
```
**Expect:** nothing from either (a hit on a name that is the game's own method on its own type is not a clash). For a loop marker, inspect the files a game LOOPS (music and ambience): a WAV has one if the bytes `smpl` appear
before its audio (`grep -c smpl file.wav` is a cheap test; `strings -n 4 file.ogg | grep -i LOOPSTART` for an Ogg). **A failure means:** a clash at the engine pin bump (rename on the game's side), a game that already
vendors `dr_flac` (then it is the link-order hazard of `drmp3_*`: an object placed AFTER the engine's archive is a "multiple definition of `drflac_*`" error with GNU ld; put it before or drop it), or a file whose loop is
about to change from the whole file to a part of it: say which, and whether that is what the author meant.

### 2. Build and run every suite on MSVC, both configurations (the first time S11's code meets MSVC)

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
**Expect:** no warning (the review pass's Windows-only code is in `AudioClip.cpp` (`readWholeFile`) and the `_WIN32` branch of `test_audiotransport`'s MP3 case, which prints a `Media Foundation decodes the stereo MP3 fixture to N frames` line: write N down, step 4); `100% tests passed` of 88 entries in each configuration (`test_hotreload` Skipped only if the shell is elevated; `test_reporttext` Skipped without a JDK; `test_device` and `test_gpupass` ran or Skipped
by their own rule). **A failure means:** the first compile error or warning is the finding. The likeliest are (a) `src/core/DrFlacImplementation.cpp` and the vendored `third_party/dr_libs/dr_flac.h` under MSVC (the unit is
compiled with warnings off like every vendored file; an error there is a macro the header wants, `DR_FLAC_NO_STDIO`/`DR_FLAC_NO_OGG` are set in the unit), (b) `FlacDecode.cpp` (`std::size_t`, `INT_MAX`, a `static_cast`
the MSVC `/W4` wants), (c) `AudioLedger.cpp` (a `std::map` of structs with a `glm::vec3`; `kMaxQueuedCommands` and `kMaxWrapsPerTick` as constants), (d) `-fwrapv`: **it is not given to MSVC**, and a signed overflow in
`dr_flac` on a damaged stream is undefined behaviour that MSVC turns into wraparound in practice; say if `test_audio`'s damaged-FLAC cases (1500 of them, fixed seed) behave differently here, (e) a test that fails only on
MSVC (a `%zu`, a path separator in `test_audio`'s `--mp3-dir` cases, a float formatting). A count that differs from step 3 with no failure line is a group that did not run (read its `NOT CHECKED` lines).

### 3. The numbers to compare on every machine

```bash
for t in test_audiotransport test_audio test_mixer test_audiospatial test_activation test_scriptabi test_scripts test_simdriver; do build-msvc/tests/Release/$t.exe | tail -1; done
```
```powershell
foreach ($t in "test_audiotransport","test_audio","test_mixer","test_audiospatial","test_activation","test_scriptabi","test_scripts","test_simdriver") { & "build-msvc\tests\Release\$t.exe" | Select-Object -Last 1 }
```
**Expect** (the cloud's lines; Clang 18.1.3 printed the same counts): `test_audiotransport: 1567 checks, 0 failures`, `test_audio: 730 checks, 0 failures` (from the repository root; `727` from the build folder, because three
checks read files relative to it), `test_mixer: 640`, `test_audiospatial: 291`, `test_activation: 268`, `test_scriptabi: 821`, `test_scripts: 262`, `test_simdriver: 1884`, each `0 failures`. Run from the repository root.
**A failure means:** a failure line is a finding with its file and line; the ledger's cases hold the finish tick to a recurrence written out in doubles in the test, so a failure there on MSVC is a double-arithmetic
finding (`/fp:precise` is the default and should agree; say what `/fp` the build used) and not a number to loosen.

### 4. The MP3 measurement that decides card step 8 (an agent on Windows, one run per game, BEFORE step 8 is asked for)

Card step 8 would move Windows MP3 from Media Foundation to `dr_mp3`, so that a clip has the same length on every platform (the ledger needs that) and a loop marker means the same frame. It shifts every Windows MP3's
start (about 12 ms for Magic Portals' headerless files, measured on 46; unmeasured for Penumbra, and by far more for a file with a LAME header). The measurement is a tool that already exists:

```bash
build-msvc/tests/Release/test_audio.exe --mp3-dir "<Penumbra soundfx folder>"
build-msvc/tests/Release/test_audio.exe --mp3-dir "<Magic Portals sound folder>"
```
```powershell
& "build-msvc\tests\Release\test_audio.exe" --mp3-dir "<Penumbra soundfx folder>"
& "build-msvc\tests\Release\test_audio.exe" --mp3-dir "<Magic Portals sound folder>"
```
**The Media Foundation half of this tool has never read a real file** (its self-test ran the comparing columns on the suite's own fixtures in CI's MSVC run of 27 December 2026 and passed, printing no numbers): on the cloud (Linux) `kDecodedByMediaFoundation` is false, the tool decodes with `dr_mp3` alone, and every column that compares the two (the `dr_mp3` frame count, `d=`, `lag`, `err`, `corr`, the
`FINDING:` words and the last summary line) is code that was written and compiled on Linux with that branch compiled out. The first run over a game's folder is therefore also the first time the comparison's output is read: read a row's numbers against the
file before trusting the summary. (Its self-test, `testTheMp3FolderToolFailsWhereItShouldAndPassesWhereItShould`, now reads the tool's words from a file and prints nothing into a passing run: a passing `test_audio` has no `FAIL` line.)
It decodes every `.mp3` in the folder with Media Foundation (`AudioClip::Load`) and with `dr_mp3` on the same bytes, and prints, per file, both frame counts and `d=<frames> (<ms> ms)`, the difference; then the worst of
them, any file one decoder refuses and the other does not, and a total. Save both outputs whole (`> mp3-penumbra.txt`). **Expect** (the card's own numbers): Magic Portals' 46 files differ by about 12 ms each (528 samples at
44.1 kHz, the decoder's own delay, which Media Foundation cuts and `dr_mp3` keeps for a headerless stream); Penumbra's 16 are unmeasured, so write them down. **What the numbers decide (the owner decides):** if a Penumbra file shows a
difference past 100 ms, `test_pn_audio`'s 0.1 s duration check will move on Windows (widen it, or have Penumbra decode through the engine everywhere, which its `EngineDecodes` already does on Windows); a file that one
decoder refuses and the other does not is a finding on its own. Nothing is committed from this step: the output goes in the Outcome, and card step 8 is a follow-up that starts from it. **What this step now also decides, and the review pass moved:** the ledger measures an MP3 with `dr_mp3` on every platform
(`AudioClip::LoadForLength`), so the d= column is not a risk to the replay of a ledger-playing game on Windows; it is the distance between what the ledger says is over and when the voice ends, on Windows, until step 8 lands.

### 5. The editor's Pause, with a scene that plays sound (a person, headphones; the one line no suite can reach)

Open the editor on a machine with a sound device (`SupersonicEngine`, from the repository root). Make a scene with two entities, each with an **Audio Source** (Add Component). In each one's Inspector panel: tick **Playing** and **Looping**, set **Spatial Blend** to 0, type `Sfx` (first entity) and `Music` (second) in the **Group** text box (it is a text box, not a menu),
and set the clip by dragging a music-length file onto the component (there is no path field: the line under **Priority** reads `Clip: <none>   (drop a .wav here)` until a file is dropped, then `Clip: <the path>`); any `.ogg` or `.wav` of a game's, a minute or more, because
`assets/audio/ambient.wav` is two seconds and too short to hear a resume. Press **Play**,
then **Pause**, wait three seconds, then Pause again (resume), then **Stop**.

**Expect:** after Pause the Sfx source falls silent within a fraction of a second with no click, and the Music source carries on; after the resume the Sfx source continues from the place it stopped (not from the
start of the file: with a long file that is audible) with no click; Stop silences both as before. The log shows no new warning. **A failure means:** if both go quiet, `SetGroupPausesWithSimulation` defaults are wrong
(Music and Ui are meant to follow nothing); if the Sfx source restarts at the top, the voice was stopped and started again by the frame loop, and `SupersonicApp`'s `SetSimulationPaused` line (the one S11 added there) is
being fed the wrong condition; a click at either edge is a step in the ramp (the mixer's cases hold the ramp to 128 frames).

### 6. The transport by ear (a person, headphones; `audio_listen_host`)

`audio_listen_host` is built beside the suites by the build of step 2 (`tests/CMakeLists.txt`, with the warnings as errors under `SUPERSONIC_WERROR`); it is a program and not a suite, so `ctest` does not run it, and the paths below are where a Visual Studio build puts it.

```bash
build-msvc/tests/Release/audio_listen_host.exe "<a music file of a game>"
build-msvc/tests/Release/audio_listen_host.exe "<a music file of a game>" --headless     # the same lines with no sound: a control that it runs
```
```powershell
& "build-msvc\tests\Release\audio_listen_host.exe" "<a music file of a game>"
& "build-msvc\tests\Release\audio_listen_host.exe" "<a music file of a game>" --headless
```
It plays the file looping and, at fixed seconds, pauses (1.5), resumes (2.5), seeks to the start (3.5), fades down (4.5, linear) and up (5.5, equal power), sets loop points at a quarter and a half of the clip (6.5,
only for a clip of a second or more) and stops with a fade (9.0), printing each action with the position the engine reports and every event it polls. **Expect to hear:** nothing click at the pause or the resume, and the
position printed at the resume is the one printed at the pause plus 2.7 ms (the ramp), never 0; the seek is the one audible cut (it should be, a hard cut is what it is); the fade down and the fade up are smooth, and
the equal-power one does not dip in the middle; from 6.5 s the sound repeats the part between a quarter and a half of the clip, a `Looped` event line each time; at the end `Finished` and `done; the voice is over`, exit 0.
Without a device and without `--headless` it prints `NOT CHECKED` and exits 77. **A failure means:** a click at pause or resume is the finding the mixer's cases are meant to rule out (write down the file, the rate of the
device and what you heard); a position that restarts at the resume, or a fade that steps, is a number the cloud held and a real device disagrees with.

### 7. FLAC, 24-bit and loops from a file, by ear (a person, headphones; `test_audio --play`)

You need four files of your own, because the cloud's fixtures are a sawtooth and a tone, and what a loop sounds like is a music file's business: (a) a **FLAC** and the **WAV** it was made from (`flac -d`, or
`ffmpeg -i in.flac out.wav`), (b) a **24-bit WAV** (any DAW; `ffmpeg -i in.wav -c:a pcm_s24le out24.wav`), (c) a **WAV with a `smpl` chunk** whose loop is in the middle of the file with a distinct intro (Wavosaur,
GoldWave and Reaper's render-with-loop-markers write one), and (d) an **Ogg** with `LOOPSTART` and `LOOPLENGTH` comments (`vorbiscomment -a -t LOOPSTART=<frames> -t LOOPLENGTH=<frames> file.ogg`).

```bash
build-msvc/tests/Release/test_audio.exe --play flac.flac 6
build-msvc/tests/Release/test_audio.exe --play twin.wav 6
build-msvc/tests/Release/test_audio.exe --play track24.wav 6
build-msvc/tests/Release/test_audio.exe --play looped.wav 20 0 loop
build-msvc/tests/Release/test_audio.exe --play looped.ogg 20 0 loop
```
```powershell
& "build-msvc\tests\Release\test_audio.exe" --play flac.flac 6
& "build-msvc\tests\Release\test_audio.exe" --play twin.wav 6
& "build-msvc\tests\Release\test_audio.exe" --play track24.wav 6
& "build-msvc\tests\Release\test_audio.exe" --play looped.wav 20 0 loop
& "build-msvc\tests\Release\test_audio.exe" --play looped.ogg 20 0 loop
```
**Expect:** the FLAC and its WAV twin are the same sound at the same level (the cloud held them equal sample for sample; the ear confirms the level and the absence of a decoder's noise); the 24-bit file plays at the level
of its 16-bit twin, not louder or quieter; with `loop` the WAV and the Ogg play the intro once and then repeat the marked part, never the whole file again, and the seam is where the marker is. **A failure means:** a FLAC
at the wrong level is a depth conversion (the decoder keeps 16 bits for 16 and under and 24 packed for deeper); a loop that repeats the whole file means the marker was not read (check the file with the tool you wrote it
with: a `smpl` loop of type forward, a tag in the Vorbis comment block and not a tag of the container); a seam that clicks is a marker that is not on a zero crossing, which is the file's.

### 8. The script block with a real plugin and a real device (an agent, then ears; the plugin rebuilt for the context's new size)

```bash
cmake --build build-msvc --config Release --target GameScripts
build-msvc/Release/SupersonicEngine.exe        # from the repository root
```
```powershell
cmake --build build-msvc --config Release --target GameScripts
& "build-msvc\Release\SupersonicEngine.exe"
```
In the editor, add the script **AudioDemoScript** (the sample plugin's) to an entity that has a transform, with `assets/audio/ambient.wav` as it plays by default, press Play, and walk the entity (or the listener) to the
left and right of the camera. **Expect:** a sound every `interval` ticks, once the last has ended, heard from where the entity is (to the left when it is to the left), and not before the last has ended. Then rebuild a
plugin of a game against the new `ScriptPluginApi.h` (14.9, the context 160 bytes on a 64-bit build) and load it: it loads, its own scripts run, and a plugin built against the OLD header still loads with no audio block.
Then, as a user who is not an administrator, `ctest --test-dir build-msvc -C Release -R test_hotreload`: it **runs** (it is Skipped only as root or elevated) and passes. **A failure means:** a plugin refused at load names
both numbers (a plugin built against 14.9 loaded by an older engine, which is by design); a sound that is not placed (centred) is `AudioSystem::positionalSpatial`'s listener, and `AudioSystem::FindListener` found no
listener or camera; `test_hotreload` failing as a normal user is its own finding.

### 9. Both games' suites against this branch as the engine pin (an agent, per game)

Point each game's `add_subdirectory` pin at this branch and build it with its own compiler and run its suites, exactly as in S10's step 7. **Expect:** no golden moves, no replay hash moves, and no test of a game's own
audio changes (neither game calls the ledger or the block; the only audio path S11 changed for a game that calls `AudioEngine` directly is a clip that carries a loop marker). Record which tests moved and why in the Outcome:
the card's rule is that a moved value in a game is the most important thing you can find. If a game's plugin target is built against `ScriptPluginApi.h`, it must be rebuilt (step 8).

### 10. Syntax passes for the platforms nothing here has compiled (an agent with the NDK and Xcode, per platform)

S11 touched `AudioClip.cpp`, `FlacDecode.cpp`, `DrFlacImplementation.cpp`, `AudioMixer.cpp`, `AudioEngine.cpp`, `AudioLedger.cpp`, `AudioClipInfo.cpp`, `AudioSystem.cpp`, `ScriptEngine.cpp` and the CMake for `dr_flac`,
none of them platform code, so this is a compiler's pass over them and not a port:

```bash
# Android (NDK clang, armv8 and x86_64), from a configured Android build of a game's tree or `cmake -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26`
cmake --build build-android --target SupersonicCore
# Apple (Xcode, macOS and an iOS simulator)
cmake -B build-apple -G Xcode && cmake --build build-apple --config Release --target SupersonicCore
```
```powershell
# the same, from a machine that has the Android NDK; Apple needs a Mac
cmake --build build-android --target SupersonicCore
```
**Expect:** the library builds with no warning from the files above (and `dr_flac` compiles with `-fwrapv` on both). **A failure means:** the first diagnostic is the finding; on Apple the likeliest is a vendored-header
warning promoted by a game's own flags (the unit is compiled with warnings off in this tree).

### 11. A second CPU, and the determinism claims (an agent, one other machine)

```bash
bash tools/check.sh replay
bash tools/check.sh bench
```
```powershell
# no PowerShell form of check.sh: use Git Bash, or run tools/verify-replay.ps1 -Config Release -ExpectCheckpoints <the pins of AGENTS.md> (written and not run on the cloud)
```
**Expect:** the eleven pins reproduced exactly with every control caught, and `physics_bench`'s four held checksums. S11 adds the ledger to the tick and to the state hash, guarded so that a world that never plays a sound
hashes as before; **a pin that moves on the second machine is the most important thing you can find**, and not a value to re-pin. The ledger's recurrence is in doubles, and **what is pinned is `testTheLedgersFoldOfAFixedScriptIsPinnedAtTenPlaces`** (review pass): ten folds of the ledger along one fixed script, written in `tests/test_audiotransport.cpp`
(`0xae9ac3772f8ab9bf 0x20d11acb4ed1746a 0xd91a7b3f67472e22 0xd9e685b67bf60981 0xa27980bdf42afc53 0x9993cab774e6f327 0x48e7577d2f5400ce 0xd936121dc39e3d47 0xc4cc71749088ac01 0x241ee87ec16f85da`), which GCC 13.3 and Clang 18.1.3 print identically on x86-64
and nothing else has run. Nothing else holds the VALUE of a ledger hash: the replay checkpoints, `kCanonical` and the corpus all run with no ledger. So on the second machine **`test_audiotransport` must pass whole**, and a failure of that one case
(its message prints the number the machine made) is a double-arithmetic or `StateHash::Mixer` difference between CPUs or compilers, found: say which CPU and compiler, and do not re-pin it. The same holds on MSVC in step 2.

### 12. Two findings that are not S11's, for the owner

- **A pre-existing defect in vendored `stb_vorbis`** (found while fuzzing the decoders), **FIXED by the review pass** as a marked `SUPERSONIC PATCH` (THIRD_PARTY_LICENSES.md, "Local changes to vendored code"): a damaged Ogg could make `setup_malloc`
  fail and `vorbis_deinit` then walk a null list. `testADamagedOggCommentHeaderIsRefusedAndNeverCrashes` in `test_audio` holds it (against the unpatched library it ends the process with a segmentation fault). If you do not want the patch, revert the commit `third_party/stb/stb_vorbis.c`
  carries and drop the case; nothing else depends on it. On MSVC the case needs no allocator switch (it is `mallopt` on glibc only): say if it passes there.
- **`dr_flac` on MSVC has no `-fwrapv` equivalent.** If step 2 shows a difference in the damaged-FLAC cases, say so; the decoder itself rejects the streams that need the overflow (the unit's flag is for UBSan runs).

### 13. The list of Wave 0, Wave 1 and Wave 2 handoffs still open

The queue file `docs/planning/2026-12-05-local-testing-queue.md` lists them; S11's rows below are renumbered into its Section 8 by whoever appends them. **At the integration of the three Wave 2 lanes the script ABI minor
is renumbered** (this lane's 14.9 becomes whatever the integrator gives it); step 8 is run again at that tip.

### 14. The audio thread: ThreadSanitizer on a machine with a sound card, and a soak (an agent on Linux if there is one, then a person on Windows)

The review pass found that the first version of this document said nothing of S11 ran on the audio thread. The transport does (the pause and resume ramps, seeks, fades, loop points, the scheduled start, the events), inside `AudioMixer::Mix`
under the mixer's mutex. The cloud's check is a case that makes every locked call of the mixer on each of two game threads while a third mixes (`testMixerSurvivesConcurrentParameterChanges`, 640 checks in `test_mixer`), run under ThreadSanitizer with the lock
deleted from each of the thirty locked calls in turn to prove it can fail (the table is in the README of the review mutants). **What no machine here has is a real device callback thread.**

```bash
bash tools/check.sh tsan        # Linux only (TSan has no MSVC form); with a sound card, so that test_audio's device legs run rather than say NOT CHECKED
```
```powershell
# Windows has no ThreadSanitizer. Run the editor with the step 5 scene for ten minutes, pressing Pause and Play and Stop in turn every few seconds, with a pad of music looping; watch the statistics panel's audio rows (underruns, dropped events)
& "build-msvc\Release\SupersonicEngine.exe"
```
**Expect:** `tsan` ends `100% tests passed` for the suites it lists (the cloud ran only `test_mixer`, with `halt_on_error=1`, on lavapipe's box with no sound card); the ten-minute run has no click, no stuck voice, no growing underrun count and no
`eventsDropped` that climbs without a reason. **A failure means:** a TSan report names the unlocked access (a finding in `AudioMixer.cpp`); a click at Pause that the cloud's ramp cases do not see is the device's; write down the device and the buffer size.

### 15. A reset on a real device: the editor's Stop ends a ledger sound at once (a person, headphones)

Add **AudioDemoScript** (the sample plugin's, step 8) to an entity with `interval` small (say 30) so that it keeps playing `assets/audio/ambient.wav`, which is two seconds long. Press **Play**, wait for the sound to start, then press **Stop**
while it is sounding. **Expect:** it ends AT ONCE (the voice is stopped by the reset: `AudioLedger::Reset` finds the attached engine); before the review pass it played to its end, because the editor's Stop is followed by no `AudioSystem::Update`.
**A failure means:** the sound outlives Stop: the engine was not found in the registry's context at the reset (`AudioSystem::Attach` is called by `SupersonicApp`), and a looping ledger sound would then sound for as long as the editor stayed in Edit mode.
(The other half of the fix, a group's gain given back to the gain the GAME had and not to 1, needs a game that calls both `AudioEngine::SetGroupGain` from a volume slider and a script's `setGroupVolume`; neither game does, so only the suite
holds it, with a real `AudioEngine` pumped headless. A game that adopts the block adds it to its own volume-slider test.)

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect); Section 8 of the queue says each wave appends its rows as W2.nn, so the numbers below
are S11's own and are renumbered there.

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S11.01 | Both games grepped for the new names, for `dr_flac`, and for loop markers and FLACs in their assets | both | agent | no clash; say which files carry a marker |
| S11.02 | Build and run every suite, MSVC, Debug and Release (the first compile of the mixer's transport, the ledger and the FLAC decoder) | both | agent | 88 entries; zero warnings; the first error is a finding |
| S11.03 | The numbers: `test_audiotransport` 1567, `test_audio` 730, `test_mixer` 640, `test_audiospatial` 291, `test_activation` 268, `test_scriptabi` 821, `test_scripts` 262, `test_simdriver` 1884 | both | agent | the cloud's lines in step 3 |
| S11.04 | `test_audio --mp3-dir` over Penumbra's 16 and Magic Portals' 46 MP3s, Media Foundation against `dr_mp3`, BEFORE card step 8 | Windows | agent | about 12 ms for Magic Portals; Penumbra's to be written down |
| S11.05 | The editor's Pause with a scene that plays sound (Sfx falls silent, Music carries on, the resume continues) | both | ears | step 5's Expect |
| S11.06 | `audio_listen_host`: pause, resume, seek, two fades, loop points, a stop with a fade, by ear | one | ears, headphones | step 6's Expect |
| S11.07 | A FLAC against its WAV twin, a 24-bit WAV, a WAV and an Ogg that carry a loop, by ear | one | ears, headphones | step 7's Expect |
| S11.08 | `AudioDemoScript` through a real device, a game's plugin rebuilt for 14.9, `test_hotreload` as a non-root user | both | agent and ears | step 8's Expect |
| S11.09 | Both games' suites against this branch as the engine pin | both | agent | no golden moves |
| S11.10 | NDK and Xcode builds of `SupersonicCore` (the files S11 touched) | one each | agent | no diagnostics |
| S11.11 | A second CPU's `tools/check.sh replay` and `bench` | one | agent | the pins as recorded |
| S11.12 | Re-run S11.08 at the integration tip, after the ABI minor is renumbered | one | agent | as step 8 |
| S11.13 | `tools/check.sh tsan` on a Linux machine with a sound card, and a ten-minute Pause/Play/Stop soak of step 5's scene on Windows (review finding 11) | one each | agent, then ears | step 14's Expect |
| S11.14 | The editor's Stop while an `AudioDemoScript` sound is sounding: it ends at once (review finding 4) | one | ears | step 15's Expect |
| S11.15 | The ledger's ten pinned folds (`testTheLedgersFoldOfAFixedScriptIsPinnedAtTenPlaces`) on a second CPU and on MSVC (review finding 10) | one each | agent | `test_audiotransport` passes whole; a failure prints the number the machine made |
| S11.16 | The Windows MP3 pieces written in the review pass compile and pass: `readWholeFile`'s UTF-8 path, `LoadMp3Portable`, `LoadForLength`, and the `_WIN32` branch that prints Media Foundation's frame count for the stereo fixture (findings 1, 5, 20) | Windows | agent | step 2 clean; the printed line names N |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)
