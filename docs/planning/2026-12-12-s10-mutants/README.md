# S10 mutants and the statement-deletion sweep (12 December 2026)

What the audio core's tests were asked, and what they answered. A suite that passes says nothing until a defect has been put in front of it, so each behaviour S10 added was broken on purpose, one defect at a time, in a scratch
worktree, and the suites that could see it were run. A defect no suite fails is a finding: it got a case, or it is written below with its reason. The same was done to every statement S10 added (the sweep). The cloud that did this
has no sound card, so what is held is what the mixer COMPUTES (a headless engine renders to a buffer a test reads), never what anyone hears.

## What is here

| What | Where |
|---|---|
| The 183 named defects, one patch each, against the final sources | [patches/](patches/) (`<id>-<name>.patch`) |
| The same list with what each breaks, the first run's verdict and the final run's | [mutants.tsv](mutants.tsv) (and the table below) |
| The statement-deletion sweep on the final sources, every statement with its verdict and, for the 17 that are not "killed", the reason | [sweep-results.tsv](sweep-results.tsv) |
| The tools that made them | [tools/common.py](tools/common.py) (which suites are built and run for a mutant of which file, in two stages), [tools/run_mutants.py](tools/run_mutants.py) (the named defects), [tools/sweep.py](tools/sweep.py) (the statements) |

```bash
git worktree add --detach /tmp/w1-mut-s10 <the S10 tip>
cmake -S /tmp/w1-mut-s10 -B /tmp/w1-mut-s10/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF     # -DSUPERSONIC_WERROR=OFF for the sweep (below)
WT=/tmp/w1-mut-s10 OUT=/tmp/s10-out python3 docs/planning/2026-12-12-s10-mutants/tools/run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
WT=/tmp/w1-mut-s10 BASE=0c09aac OUT=/tmp/s10-sweep python3 docs/planning/2026-12-12-s10-mutants/tools/sweep.py list | run [files...]
```

A mutant is killed by the FIRST stage that fails: the mixer's own suite (`test_mixer`) for a defect in `AudioMixer`, then the others (`test_audiospatial`, `test_audio`, `test_activation`, `test_audiowake`,
`test_audiostreamkeeper`); `test_audio` and `test_audiospatial` first for `AudioEngine`; `test_audiospatial` for `AudioSystem`; `test_serialize` then `test_undo` for the codec; `test_launchoptions` for the parser. A mutant
that does not compile is reported as that and is not a verdict. **`ctest --timeout` does not override a test's own `TIMEOUT` property (300 s here), so the judge wraps ctest in `timeout` and kills the scratch tree's test
binaries by path**: a deletion that makes a loop endless is "killed (timeout)" in 75 seconds. The sweep tree is built WITHOUT `SUPERSONIC_WERROR`, because deleting the only use of a variable or parameter is a compile
error under it and that says nothing about the tests (the named defects are written to compile under it, with `(void)` forms).

## The named defects (183)

Prefixes: **M** the mixer (ramps, groups, the cap, stealing, virtual voices, the play status, the finish flag), **S** `AudioSystem::FindListener`, **C** `AudioSystem::ComputeSpatial`, **U** `AudioSystem::Update` (the component
source), **E** the engine (headless, pump, groups, the cap report), **L** `--no-audio`, **K** the codec keys.

- **First complete run (182 defects):** 144 caught, 9 did not compile, 29 survived. The nine that did not compile (M53, M71, S10, U07, U13, U18, E17, K11, K29) were rewritten with `(void)` forms: eight are caught and M71 survives.
  The 29 survivors: **26 were answered with a case** (M02 M10 M22 M23 M38 M54 M56 M60 M63 M65 M66 M67 M68 in `test_mixer`; S04 C09 C11 C19 C23 C24 C25 C26 U05 U06 E01 E07 E12 in `test_audiospatial`: the commit "S10 mutation pass, round 1"),
  **M55 was answered by a new statistic** (below), and M25 and L03 stay. **The final run (183 defects: the 182 and M72, on the closing sources and tests) caught 180, and three stay:**
  - **M25 `cap-counts-dying` is EQUIVALENT.** `takeFrom` retargets the victim's volume to 0, so `targetGain(voice) > 0` already excludes a voice the cap took: `!voice.dying` in `countsAsAudible` is belt and braces that no input reaches.
  - **M71 `advance-overruns`** (`Ramp::advance` without its clamp) is observable only after 2^32 frames, 24.8 hours at 48 kHz, of one mixer: no test runs that long, and the clamp is what keeps the counter from wrapping then.
  - **L03 `no-audio-not-used`** (`audioOptions.headless = options.noAudio;` deleted from the app's constructor) is not a suite's to catch, because no suite can construct the app. [tools/verify-no-audio.sh](../../../tools/verify-no-audio.sh)
    runs the real engine with and without the flag, and FAILS on this mutant ("FAIL --no-audio: no \"[AudioEngine] headless (no device).\"", exit 1; `tools/check.sh frames` runs it).
- **M55 `sweep-keeps-dying` was the first real finding**, not an equivalent: a one-shot the cap took the slot of is out of reach of every call (`VoiceCount`, `IsPlaying`, `PositionOf` and `Stats().voices` skip it), so a sweep that never
  removed it left a dead voice in the mixer per steal and nothing could see it. `AudioStats::fading` (new, additive) counts them, `testAStolenOneShotLeavesTheMixerAfterItsFade` reads it, and M55, M52's new form and M72 are caught.
- The E-series was run again after the last case (`testTheEngineSaysInTheLogThatItHasNoDeviceAndWhenTheCapActed`, `testPumpingIsForTheHeadlessEngineOnly`): 20 of 20 caught (E08, a pump that takes NaN seconds, by running for ever).

## The statement-deletion sweep

Every statement S10 added to `AudioMixer.cpp`, `AudioSystem.cpp`, `ComponentCodec.cpp`, `LaunchOptions.cpp`, `SupersonicApp.cpp` and, from the part of `AudioEngine.cpp` every backend shares (`initHeadless` on), is deleted in turn
(declarations, `return` before a closing brace, comments and braces are not candidates), the suites run, and the file is put back.

- **First pass (the sources of the step 7 commit, `-Werror` on): 210 statements, 156 caught, 32 did not compile, 22 survived.** The survivors that were not equivalents became the cases of rounds 2 and 3.
- **Final pass (the closing sources and tests, no `-Werror`): 212 statements, 195 caught, 13 survived, 4 do not compile.** The 13:

| Statement | Why it stays |
|---|---|
| `AudioEngine.cpp:854` `if (frames == 0) return 0;` | EQUIVALENT: with no buffer the loop does not run, with one `Mix(out, 0)` writes nothing; it answers 0 either way |
| `AudioEngine.cpp:902` `status = AudioPlayStatus::Started;` | EQUIVALENT: `AudioMixer::Add` sets it first, and every refusal above has returned |
| `AudioEngine.cpp:925` `params.pitch = pitch;` | **Answered:** `testTheLegacyPlayStartsAVoiceAtItsPitch`, which fails with the line deleted |
| `AudioMixer.cpp:241` `if (it == end \|\| it->id != id) return;` in `takeFrom` | UNREACHABLE: its one caller passes an id it just found, in the same locked call |
| `AudioMixer.cpp:472` `if (m_voices.empty()) return;` in `Mix` | EQUIVALENT: it skips the clamp over a block of zeros |
| `AudioSystem.cpp:141`, `:168`, `:297` `break;` | EQUIVALENT: the break of the last case of a switch (a label with nothing after it, `:170`, does not compile) |
| `AudioSystem.cpp:189` `if (!std::isfinite(pan)) pan = 0.0f;` | UNREACHABLE: the distance is finite and above 0.0001 here, and both vectors are unit vectors |
| `AudioSystem.cpp:242` `audio.Stop(source.voice);` of a finished voice | EQUIVALENT: `ReapFinishedVoices` frees it at the end of the same `Update` |
| `AudioSystem.cpp:302` `continue;` after a fresh `Play` | EQUIVALENT: it would fall to `SetVoiceParameters` with the numbers the voice was just started with |
| `SupersonicApp.cpp:161` and `:162` (the engine's options and its construction) | Not a suite's: held by `tools/verify-no-audio.sh`, which fails on each deletion (shown for both) |

The 4 that do not compile are the sweep's own artefacts, each the first statement of an if/else or the last line of a statement of several lines (`AudioMixer.cpp:374`, `AudioSystem.cpp:170` and `:290`, `ComponentCodec.cpp:579`); the
behaviour each carries is the named defects' (M-series group ramp, the rolloff words, the retry wait, the Primary key), all caught.

## What neither of them reads

- **The device backends.** The ALSA thread, the AAudio callback and the CoreAudio render callback (`AudioEngine.cpp` above the shared section), and the whole XAudio2 output device, are run by no suite, here or anywhere: no machine of the
  cloud's has a sound card or a Windows SDK. The sweep begins at the shared section for that reason. The local handoff's steps 2, 4, 5 and 11 are what read them.
- **The editor's panels** (`InspectorPanel.cpp`, `SceneHierarchyPanel.cpp`): compiled by every build and read by no suite; the handoff's step 9 is eyes.
- **Anything audible.** A ramp that is 128 frames long and straight is a number; whether it is click-free in a room is ears.

## The named defects, table

Verdicts are the suites that failed; "killed (timeout)" is a defect that makes a test run for ever; "does not compile" is a mutant that the compiler refused (rewritten, see above). The first run is the one before the cases of the mutation pass.

| Id | Name | What it breaks | First complete run | Final run |
|---|---|---|---|---|
| C01 | inverse-factor-ignored | the rolloff factor does nothing for the inverse model | killed test_audiospatial | killed test_audiospatial |
| C02 | linear-span-wrong | the linear model reaches zero at the wrong distance | killed test_audiospatial | killed test_audiospatial |
| C03 | log-denominator-wrong | the logarithmic model reaches zero at the wrong distance | killed test_audiospatial | killed test_audiospatial |
| C04 | log-numerator-unscaled | the logarithmic model is not in units of the reference distance | killed test_audiospatial | killed test_audiospatial |
| C05 | none-attenuates | the none model attenuates | killed test_audiospatial | killed test_audiospatial |
| C06 | tail-band-missing | the inverse model steps from 0.0375 to 0 at maxDistance (a click) | killed test_audiospatial | killed test_audiospatial |
| C07 | tail-band-from-half | the tail band is the last half, not the last tenth | killed test_audiospatial | killed test_audiospatial |
| C08 | tail-band-floor-dropped | a reference distance past 0.9 of the maximum starts the band inside the reference distance | killed test_audiospatial | killed test_audiospatial |
| C09 | attenuation-unclamped | a factor above one makes a negative attenuation | SURVIVED | killed test_audiospatial |
| C10 | beyond-max-not-silent | beyond maxDistance is whatever each model says | killed test_audiospatial | killed test_audiospatial |
| C11 | inside-reference-attenuated | inside the reference distance a large factor attenuates | SURVIVED | killed test_audiospatial |
| C12 | blend-pan-not-scaled | a half-positional source pans fully | killed test_audiospatial | killed test_audiospatial |
| C13 | blend-gain-formula | a blend of zero is silent, not the source as authored | killed test_audiospatial | killed test_audiospatial |
| C14 | blend-nan-is-flat | a NaN blend is not positional | killed test_audiospatial | killed test_audiospatial |
| C15 | blend-unclamped | a blend of 3 amplifies | killed test_audiospatial | killed test_audiospatial |
| C16 | xy-keeps-depth | a planar XY listener counts depth as distance | killed test_audiospatial | killed test_audiospatial |
| C17 | xz-keeps-height | a planar XZ listener counts height as distance | killed test_audiospatial | killed test_audiospatial |
| C18 | xy-right-unprojected | a turned planar XY listener pans by the part of its axis across the plane | killed test_audiospatial | killed test_audiospatial |
| C19 | xz-right-unprojected | a turned planar XZ listener pans by the part of its axis across the plane | SURVIVED | killed test_audiospatial |
| C20 | plane-axis-fallback-zero | a planar listener whose axis points across the plane has no pan | killed test_audiospatial | killed test_audiospatial |
| C21 | non-finite-source-heard | a source at infinity is heard as a NaN | killed test_audiospatial | killed test_audiospatial |
| C22 | pan-sign | a source on the right is heard on the left | killed test_audiospatial | killed test_audiospatial |
| C23 | reference-floor-dropped | a reference distance of zero divides by zero | SURVIVED | killed test_audiospatial |
| C24 | factor-floor-dropped | a negative factor gets louder with distance | SURVIVED | killed test_audiospatial |
| C25 | factor-nan-is-zero | a NaN factor does not attenuate | SURVIVED | killed test_audiospatial |
| C26 | max-nan-is-far | a NaN max distance is not silent | SURVIVED | killed test_audiospatial |
| E01 | headless-rate-default | a headless engine with no rate asked for is 44.1 kHz | SURVIVED | killed test_audiospatial |
| E02 | headless-mono | a headless engine mixes mono into a stereo buffer | killed test_audiospatial | killed test_audiospatial |
| E03 | headless-unavailable | a headless engine refuses every sound | killed test_audio,test_audiospatial | killed test_audio,test_audiospatial |
| E04 | headless-autopump-not-kept | AudioEngineOptions::autoPump does nothing | killed test_audiospatial | killed test_audiospatial |
| E05 | pump-carry-kept | the fraction of a frame is carried twice | killed test_audiospatial | killed test_audiospatial |
| E06 | pump-no-epsilon | a step of 0.01 s renders 479 frames and drifts | killed test_audiospatial | killed test_audiospatial |
| E07 | pump-no-stall-clamp | a stall of an hour renders an hour of sound | SURVIVED | killed test_audiospatial |
| E08 | pump-zero-and-nan-pass | a NaN delta reaches the carry | killed test_audiospatial | killed timeout |
| E09 | pump-not-counted | FramesPumped stays zero | killed test_audiospatial | killed test_audiospatial |
| E10 | pump-ignores-buffer | a caller that wants the samples gets none | killed test_audiospatial | killed test_audiospatial |
| E11 | stolen-path-kept | the engine goes on knowing the path of a voice the cap took | killed test_audiospatial | killed test_audiospatial |
| E12 | failed-voice-registered | a refused play registers the invalid voice | SURVIVED | killed test_audiospatial |
| E13 | no-device-status-lost | an engine with no device says Started | killed test_audiospatial | killed test_audiospatial |
| E14 | clip-status-lost | a missing file says Started | killed test_audiospatial | killed test_audiospatial |
| E15 | loop-priority-flat | a loop started through the old overload is no more important than a footstep | killed test_audiospatial | killed test_audiospatial |
| E16 | groups-one-too-many | a seventeenth group is defined, past the table | killed test_audiospatial | killed test_audiospatial |
| E17 | group-redefined | defining a group twice makes two | does not compile | killed test_audiospatial |
| E18 | group-empty-name | a group with no name is defined | killed test_audiospatial | killed test_audiospatial |
| E19 | report-ignores-refusals | a run that only refused voices says nothing | killed test_audiospatial | killed test_audiospatial |
| E20 | report-swaps-numbers | the line prints the stolen count as the refused count | killed test_audiospatial | killed test_audiospatial |
| K01 | rolloff-word-misspelt | a linear source is written with a word it cannot read back | killed test_serialize | killed test_serialize |
| K02 | rolloff-linear-unread | a linear source reads back as inverse | killed test_serialize | killed test_serialize |
| K03 | rolloff-log-read-as-linear | a logarithmic source reads back as linear | killed test_serialize | killed test_serialize |
| K04 | rolloff-none-unread | a none source reads back as inverse | killed test_serialize | killed test_serialize |
| K05 | rolloff-unknown-is-none | a rolloff word this build does not know is the none model | killed test_serialize | killed test_serialize |
| K06 | rolloff-none-written-as-inverse | a none source is written as inverse | killed test_serialize | killed test_serialize |
| K07 | space-xy-written-as-xz | an XY listener is written as XZ | killed test_serialize | killed test_serialize |
| K08 | space-xz-unread | an XZ listener reads back as 3D | killed test_serialize | killed test_serialize |
| K09 | space-always-written | a 3D listener gets a key and every old scene changes text | killed test_serialize | killed test_serialize |
| K10 | space-never-written | a planar listener is saved as 3D | killed test_serialize | killed test_serialize |
| K11 | space-not-read | a planar listener loads as 3D | does not compile | killed test_serialize |
| K12 | blend-always-written | a source with the default blend gets a key and every old scene changes text | killed test_serialize | killed test_serialize |
| K13 | blend-never-written | a flat source is saved as positional | killed test_serialize | killed test_serialize |
| K14 | rolloff-always-written | a default rolloff is written | killed test_serialize | killed test_serialize |
| K15 | rolloff-never-written | a linear source is saved as inverse | killed test_serialize | killed test_serialize |
| K16 | factor-never-written | a factor of 2 is saved as 1 | killed test_serialize | killed test_serialize |
| K17 | factor-always-written | a default factor is written | killed test_serialize | killed test_serialize |
| K18 | group-never-written | a Music source is saved as Sfx | killed test_serialize | killed test_serialize |
| K19 | group-always-written | a default group is written | killed test_serialize | killed test_serialize |
| K20 | priority-never-written | a priority of 200 is saved as 128 | killed test_serialize | killed test_serialize |
| K21 | priority-always-written | a default priority is written | killed test_serialize | killed test_serialize |
| K22 | group-not-escaped | a group name with a quote in it writes a broken file | killed test_serialize | killed test_serialize |
| K23 | blend-default-zero | a scene saved before the key existed loads flat | killed test_serialize | killed test_serialize |
| K24 | factor-default-zero | a scene saved before the key existed does not attenuate | killed test_serialize | killed test_serialize |
| K25 | group-default-empty | a scene saved before the key existed has a source in no group | killed test_serialize | killed test_serialize |
| K26 | priority-default-zero | a scene saved before the key existed has the least important sources | killed test_serialize | killed test_serialize |
| K27 | priority-unclamped | a hand-edited priority of 300 wraps to 44 | killed test_serialize | killed test_serialize |
| K28 | priority-clamp-254 | a priority of 255 reads as 254 | killed test_serialize | killed test_serialize |
| K29 | rolloff-not-read | every source loads with the inverse model | does not compile | killed test_serialize |
| K30 | blend-not-read | every source loads positional | killed test_serialize | killed test_serialize |
| K31 | group-not-read | every source loads in Sfx | killed test_serialize | killed test_serialize |
| K32 | factor-not-read | every source loads with a factor of 1 | killed test_serialize | killed test_serialize |
| K33 | priority-not-read | every source loads with 128 | killed test_serialize | killed test_serialize |
| K34 | priority-written-as-char | a priority is written as a character | killed test_serialize | killed test_serialize |
| L01 | no-audio-not-parsed | --no-audio is accepted and does nothing | killed test_launchoptions | killed test_launchoptions |
| L02 | no-audio-not-in-usage | --no-audio is not in the usage text | killed test_launchoptions | killed test_launchoptions |
| L03 | no-audio-not-used | the app builds a device engine whatever --no-audio says | SURVIVED | SURVIVED |
| M01 | first-block-ramps | a voice that has not been mixed yet ramps from its first value instead of taking its first parameters at once | killed test_mixer | killed test_mixer |
| M02 | add-pan-unclamped | a pan of 2 at Add takes the square root of a negative number | SURVIVED | killed test_mixer |
| M03 | unknown-group-is-master | a group that is not one of the sixteen is Master, not the default | killed test_mixer | killed test_mixer |
| M04 | group-gain-first-set-ramps | the first SetGroupGain of a mixer that has rendered nothing ramps | killed test_mixer | killed test_mixer |
| M05 | master-applied-twice | a voice in the Master group is scaled by Master twice | killed test_mixer | killed test_mixer |
| M06 | group-gain-nan-accepted | a NaN group gain is stored | killed test_mixer | killed test_mixer |
| M07 | group-ramps-not-advanced | a group gain never reaches its target | killed test_mixer | killed test_mixer |
| M08 | frames-rendered-not-counted | every SetGroupGain is a first one | killed test_mixer | killed test_mixer |
| M09 | groups-start-silent | every group starts at zero | killed test_mixer | killed test_mixer |
| M10 | voice-gain-ignores-cap | a voice the cap holds silent is heard | SURVIVED | killed test_mixer |
| M11 | ramping-groups-ignored | a group that is ramping is not applied until it has settled | killed test_mixer | killed test_mixer |
| M12 | virtual-cursor-stops | a virtual voice does not move: it comes back where it left | killed test_mixer | killed test_mixer |
| M13 | finish-flag-continues | a one-shot goes on past its end in the same block (and wraps) | killed test_mixer | killed test_mixer |
| M14 | loop-wrap-to-zero | a loop loses the fractional remainder at the wrap | killed test_mixer | killed test_mixer |
| M15 | finish-one-frame-late | a clip of N frames at step 1 is finished after N+1 | killed test_mixer | killed test_mixer |
| M16 | is-playing-after-finish | a finished voice is still playing | killed test_mixer | killed test_mixer |
| M20 | ceiling-off-by-one | the 257th live voice is made | killed test_mixer | killed test_mixer |
| M21 | ceiling-counts-only-audible | silent voices do not count to the ceiling: a game that adds zero-volume loops grows the list without end | killed test_mixer | killed test_mixer |
| M22 | cap-counts-silent | a voice at zero volume takes one of the 64 slots | SURVIVED | killed test_mixer |
| M23 | cap-counts-finished | a voice that has ended still holds its slot until it is swept | SURVIVED | killed test_mixer |
| M24 | cap-counts-held | a loop the cap silenced still holds a slot, so nothing is ever silenced for good | killed test_mixer | killed test_mixer |
| M25 | cap-counts-dying | a voice fading out under its replacement still holds the slot it gave up | SURVIVED | SURVIVED |
| M26 | silent-newcomer-takes-a-slot | a voice at zero volume takes the place of an audible one | killed test_mixer | killed test_mixer |
| M27 | no-priority-stealing | a higher priority does not take the place of a lower one | killed test_mixer | killed test_mixer |
| M28 | equal-gain-does-not-steal | a newcomer as loud as the quietest of its priority is the one refused | killed test_mixer | killed test_mixer |
| M29 | quieter-victim-test-dropped | a quieter newcomer takes the place of a louder voice of its priority | killed test_mixer | killed test_mixer |
| M30 | victim-is-newest-of-equals | on a tie the newest voice is taken from, not the oldest | killed test_mixer | killed test_mixer |
| M31 | victim-is-highest-priority | the voice taken from is the most important one | killed test_mixer | killed test_mixer |
| M32 | victim-is-loudest | among equals the loudest is taken from | killed test_mixer | killed test_mixer |
| M33 | victim-cut-not-faded | a voice taken from stops dead (a click) | killed test_mixer | killed test_mixer |
| M34 | unmixed-victim-kept | a victim that was never heard is not removed: it is audible past the cap | killed test_mixer | killed test_mixer |
| M35 | stolen-not-reported | the engine is never told which voice the cap took, and keeps its path | killed test_mixer | killed test_mixer |
| M36 | loop-victim-stolen | a loop the cap takes from is lost for good, not silenced until a slot is free | killed test_mixer | killed test_mixer |
| M37 | demote-is-a-step | a loop the cap silences stops dead (a click) | killed test_mixer | killed test_mixer |
| M38 | promote-is-a-step | a loop the cap brings back starts dead loud (a click) | SURVIVED | killed test_mixer |
| M39 | loser-loop-audible | a loop that lost the cap is heard while counted as silent | killed test_mixer | killed test_mixer |
| M40 | loser-loop-not-held | a loop that lost the cap is silent and not held: it never comes back | killed test_mixer | killed test_mixer |
| M41 | loser-loop-status-lost | the caller is told Started for a loop that is silent | killed test_mixer | killed test_mixer |
| M42 | loser-oneshot-not-counted | a refused one-shot is not counted | killed test_mixer | killed test_mixer |
| M43 | loser-oneshot-status-lost | a refused one-shot reads Started | killed test_mixer | killed test_mixer |
| M44 | ceiling-refusal-not-counted | a voice refused at the ceiling is not counted | killed test_mixer | killed test_mixer |
| M45 | ceiling-refusal-status-lost | a voice refused at the ceiling reads Started | killed test_mixer | killed test_mixer |
| M46 | steal-not-counted | a stolen one-shot is not counted | killed test_mixer | killed test_mixer |
| M47 | demote-not-counted | a silenced loop is not counted | killed test_mixer | killed test_mixer |
| M48 | loser-loop-not-counted | a loop that lost the cap is not counted | killed test_mixer | killed test_mixer |
| M49 | peak-not-tracked | the high-water mark is never raised | killed test_mixer | killed test_mixer |
| M50 | stats-virtual-ignores-silent | a voice at zero volume is not a virtual voice | killed test_mixer | killed test_mixer |
| M51 | stats-virtual-ignores-held | a loop the cap holds is not a virtual voice | killed test_mixer | killed test_mixer |
| M52 | stats-counts-dying | a voice fading out is counted as live | killed test_mixer | killed test_mixer |
| M53 | voice-count-counts-dying | VoiceCount counts a voice the cap took | does not compile | killed test_mixer |
| M54 | find-returns-dying | a caller can still reach a voice the cap took (non-const find) | SURVIVED | killed test_mixer |
| M55 | sweep-keeps-dying | a voice that has faded out is never removed | SURVIVED | killed test_mixer |
| M56 | sweep-too-early | a voice taken from is removed in the first block, before its fade | SURVIVED | killed test_mixer |
| M57 | max-voices-can-be-zero | a cap of 0 is accepted and nothing can be heard | killed test_mixer | killed test_mixer |
| M58 | max-voices-unbounded | a cap of a million is accepted | killed test_mixer | killed test_mixer |
| M60 | rebalance-newest-first | a freed slot goes to the newest of equals, not the oldest | SURVIVED | killed test_mixer |
| M61 | rebalance-quietest-first | a freed slot goes to the quietest of its priority | killed test_mixer | killed test_mixer |
| M62 | rebalance-least-important-first | a freed slot goes to the least important held loop | killed test_mixer | killed test_mixer |
| M63 | rebalance-takes-silent | a held loop at zero volume is given a slot it cannot use, and a loud one waits | SURVIVED | killed test_mixer |
| M64 | remove-no-rebalance | a voice stopped by its owner leaves its slot empty | killed test_mixer | killed test_mixer |
| M65 | set-parameters-no-rebalance | a loop turned up from zero does not take its slot back | SURVIVED | killed test_mixer |
| M66 | group-gain-no-rebalance | silencing a group does not free its slots | SURVIVED | killed test_mixer |
| M67 | set-max-no-rebalance | a larger cap does not bring back the held loops | SURVIVED | killed test_mixer |
| M68 | mix-no-rebalance | a one-shot that ends does not give its slot to a held loop | SURVIVED | killed test_mixer |
| M70 | retarget-from-target | a retarget in mid-ramp starts from the old target, not from where the ramp has reached (a step) | killed test_mixer | killed test_mixer |
| M71 | advance-overruns | a ramp advanced by a long block overflows its position | does not compile | SURVIVED |
| M72 | stats-fading-never-counted | the voices the cap took are never counted as fading, so a stolen voice left in the mixer cannot be seen | new (not in the first run) | killed test_mixer |
| S01 | listener-not-primary | a listener that is not the primary one is heard from | killed test_audiospatial | killed test_audiospatial |
| S02 | listener-ignores-activation | a listener switched off in the hierarchy still hears | killed test_audiospatial | killed test_audiospatial |
| S03 | listener-without-transform | a listener with nowhere to be is the listener, at the origin | killed test_audiospatial | killed test_audiospatial |
| S04 | listener-forward-sign | the listener faces +Z, not -Z | SURVIVED | killed test_audiospatial |
| S05 | listener-right-raw | a scaled listener pans by its scale | killed test_audiospatial | killed test_audiospatial |
| S06 | listener-space-not-copied | a planar listener hears in 3D | killed test_audiospatial | killed test_audiospatial |
| S07 | listener-position-origin | a listener hears from the origin | killed test_audiospatial | killed test_audiospatial |
| S08 | camera-fallback-ignored | with no listener the camera is not used | killed test_audiospatial | killed test_audiospatial |
| S09 | camera-right-is-front | the camera fallback pans by the camera's front | killed test_audiospatial | killed test_audiospatial |
| S10 | listener-position-local | a listener under a moved parent hears from where its local transform is | does not compile | killed test_audiospatial |
| U01 | volume-ignores-spatial | distance does not attenuate | killed test_audiospatial | killed test_audiospatial |
| U02 | pan-ignored | a source is always centred | killed test_audiospatial | killed test_audiospatial |
| U03 | source-local-position | a source under a moved parent is heard where its local position is | killed test_audiospatial | killed test_audiospatial |
| U04 | blend-not-passed | the source's spatial blend is not read | killed test_audiospatial | killed test_audiospatial |
| U05 | rolloff-not-passed | the source's rolloff model is not read | SURVIVED | killed test_audiospatial |
| U06 | factor-not-passed | the source's rolloff factor is not read | SURVIVED | killed test_audiospatial |
| U07 | group-not-passed | the source's group is not used | does not compile | killed test_audiospatial |
| U08 | unknown-group-is-master | a source with a group nobody defined is on the Master bus | killed test_audiospatial | killed test_audiospatial |
| U09 | priority-not-passed | the source's priority is not used | killed test_audiospatial | killed test_audiospatial |
| U10 | play-volume-not-spatial | a source starts at its own volume and ramps to its spatial one | killed test_audiospatial | killed test_audiospatial |
| U11 | play-pan-not-given | a source starts centred and ramps to its pan | killed test_audiospatial | killed test_audiospatial |
| U12 | oneshot-restarts | a non-looping source plays for ever | killed test_audiospatial | killed test_audiospatial |
| U13 | finished-file-is-current | a file changed on the frame the voice ended is taken for the one that played | does not compile | killed test_audiospatial |
| U14 | finished-file-kept | a source whose file changed after it played through does not play the new one | killed test_audiospatial | killed test_audiospatial |
| U15 | refused-oneshot-retries | a one-shot the cap refused tries again every frame | killed test_audiospatial | killed test_audiospatial |
| U16 | refused-loop-no-wait | a refused loop asks again every frame | killed test_audiospatial | killed test_audiospatial |
| U17 | retry-never-counts-down | a refused loop never asks again | killed test_audiospatial | killed test_audiospatial |
| U18 | retry-delta-unguarded | a negative delta lengthens the wait | does not compile | killed test_audiospatial |
| U19 | refused-is-failed-forever | a source the cap refused is marked failedToLoad and never asks again | killed test_audiospatial | killed test_audiospatial |
| U20 | failed-not-remembered | a missing file is opened again every frame | killed test_activation | killed test_activation |
| U21 | auto-pump-removed | a headless engine renders nothing between frames | killed test_audiospatial | killed test_audiospatial |
| U22 | set-parameters-own-volume | a playing source is not moved by distance | killed test_audiospatial | killed test_audiospatial |
| U23 | oneshot-end-not-seen | a one-shot is over while it plays and not when it ends | killed test_audiospatial | killed test_audiospatial |
