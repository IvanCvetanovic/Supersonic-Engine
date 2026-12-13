# S11 mutants and the statement-deletion sweep (12 December 2026)

What the audio transport's tests were asked, and what they answered. A suite that passes says nothing until a defect has been put in front of it, so each behaviour S11 added (the mixer's transport, the deterministic ledger, the
script audio block, the formats) was broken on purpose, one defect at a time, in a scratch worktree, and the suites that could see it were run. A defect no suite fails is a finding: it got a case, or it is written below with its
reason. The same was done to every statement S11 added or touched (the sweep). The cloud that did this has no sound card, so what is held is what the mixer and the ledger COMPUTE (a headless engine renders to a buffer a test reads,
the ledger is hashed), never what anyone hears.

**One of them was a real defect in the code, not in a test** (T21, below): a paused voice a higher-priority newcomer took the slot of was audible for its 128-frame fade-out, because `AudioMixer::takeFrom` set the voice's pause
ramp to "not paused". The case was written red against the code (`/home/user/w2-evidence/S11/red/closing-T21-red.txt`), the line was deleted (commit f4b2162), and the mutant that puts it back is killed.

> **Correction (13 December 2026, the review pass of S11).** Two verdicts below were true only while no test pinned a hash the ledger is part of: the named defect H02 (`fold-no-domain`, "UNOBSERVABLE") and the sweep row
> `AudioLedger.cpp:399` (`out.U64(m_entries.size())`, "EQUIVALENT: a different count with the same sum is a collision of the hash"). A count of entries that is not folded, and a ledger term of the whole hash without its
> domain, are defects a pinned value sees; the review pass pinned the ledger's fold at ten places of a fixed script and `StateHash::Compute` at four, and both are KILLED now (R70 and R98 in
> [../2026-12-13-s11-review-mutants/](../2026-12-13-s11-review-mutants/README.md)). So the 16 named defects that stay are 15 and the 41 statements that stay are 40, and "equivalent only because nothing pinned the hash"
> is the reading to distrust in the other rows too. The tables below are left as they were run.

## What is here

| What | Where |
|---|---|
| The 286 named defects, one patch each (the patch is the defect, against the sources of its run) | [patches/](patches/) (`<id>-<name>.patch`; 287 files: T21 has two, see below) |
| The same list with what each breaks, the first run's verdict and the closing run's, and what became of each of the 16 that stay | [mutants.tsv](mutants.tsv) (and the table below) |
| The statement-deletion sweep, every statement with its verdict on the first pass and, for the 100 that survived it, on the second, and a reason for every one that is not "killed" | [sweep-results.tsv](sweep-results.tsv) |
| The reasons, one line each, that the two TSVs are made from | [mutant-notes.tsv](mutant-notes.tsv), [sweep-notes.tsv](sweep-notes.tsv) |
| The tools that made them | [tools/common.py](tools/common.py) (which suites are built and run for a mutant of which file, in stages), [tools/run_mutants.py](tools/run_mutants.py) (the named defects), [tools/sweep.py](tools/sweep.py) (the statements), [tools/collate.py](tools/collate.py) (the run folders into the two TSVs) |

```bash
git worktree add --detach /tmp/w1-mut-s11 <a commit that holds the tests under judgement>
cmake -S /tmp/w1-mut-s11 -B /tmp/w1-mut-s11/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF     # -DSUPERSONIC_WERROR=OFF for the sweep (below)
WT=/tmp/w1-mut-s11 OUT=/tmp/s11-out python3 docs/planning/2026-12-12-s11-mutants/tools/run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
WT=/tmp/w1-mut-s11 BASE=7afa92a OUT=/tmp/s11-sweep python3 docs/planning/2026-12-12-s11-mutants/tools/sweep.py list | run [files...]
python3 docs/planning/2026-12-12-s11-mutants/tools/collate.py mutants <first-run dirs> -- <closing-run dirs> > mutants.tsv       # and `sweep <first-pass dirs> -- <second-pass dirs> > sweep-results.tsv`
```

A mutant is KILLED by the first stage that fails: `test_audiotransport` first (the transport, the ledger, the script block and the engine half are all read there), then the files' neighbours (`tools/common.py` has the table:
`test_mixer`, `test_audiospatial`, `test_audio`, `test_activation`, `test_audiowake`, `test_audiostreamkeeper` for the mixer; `test_scripts`, `test_scriptabi`, `test_simdriver`, `test_replay` for the ledger; `test_determinism`
for the fold; `test_audio` and `test_audiotransport` for the formats). A mutant that does not compile is reported as that and is not a verdict. **`common.py` puts a mutated file back with `git checkout -- <file>`, so the scratch
tree has to be at a commit that already holds the tests under judgement** (a tree behind the tests judges the old ones). `ctest --timeout` does not override a test's own `TIMEOUT` property (300 s), so the judge wraps ctest in
`timeout` and kills the scratch tree's test binaries by path. The sweep's second tree is built WITHOUT `SUPERSONIC_WERROR`, because deleting the only use of a variable or a parameter is a compile error under it and says nothing about
the tests (a few named defects are written with `(void)` forms to compile under it, and the rest that cannot are judged in that tree: see below).

## The named defects (286)

Prefixes: **T** the mixer's transport (`AudioMixer`: pause, seek, loop flag and points, fades, the scheduled start, positions, the cap and the take, group pause) 95; **L** the ledger (`AudioLedger`: the queue, the entries, the
tick, the fold) 66; **F** the formats (`AudioClip`, `FlacDecode`, `AudioClip.hpp`: FLAC, 24-bit WAV, the loop tags of a WAV `smpl` chunk and a Vorbis comment) 43; **D** the engine half, `AudioSystem`'s `driveLedger`, 22;
**E** the engine's API (`AudioEngine`) 21; **Z** the script audio block (`ScriptEngine`) 20; **I** `AudioClipInfo` 8; **K** the wiring (the driver's hook, the four resets in `PlayMode`, `RecordingSession`, `SceneSerializer` and
`TimeTravelDebugger`, the app's hand-over of the editor's Pause) 8; **H** the fold in `StateHash` 3. The numbers are not contiguous: a few were folded into others while the list was written.

- **First complete run (286 defects, on the sources of the step each belonged to): 219 killed, 67 survived.** (Some deletions do not compile under `-Werror`, because they leave a parameter or a function unused: 13 of the first run's, E12 for one, and the whole of the D series, which was judged in the tree built without it, D23 for one. Those were judged in the second tree, so a rerun of `run_mutants.py` in a tree with `-DSUPERSONIC_WERROR=ON` reads "does not compile" for them and is no verdict: configure the tree with `-DSUPERSONIC_WERROR=OFF` and every one of the 286 compiles.) **The 67 are the
  point of the pass.** On the closing sources, with the cases the survivors asked for, **51 of the 67 are killed and 16 stay**:
  - **One was a real defect, T21 (see above).** The first run's "survivor" was the line that was in the code: the mutant that REMOVED it was equivalent to the fixed code, so it was redefined as the inverse (the line put back),
    which is killed by `testAPausedVoiceTheCapTakesFromStaysSilentWhileItFadesOut`. Both patches are kept: `T21-take-unpause-dropped.patch` is the first definition, `T21-take-unpauses-the-voice.patch` the second.
  - **50 more got cases** (`test_audiotransport` 41, `test_audio` 10 of the closing run's kills; several were first killed by a case of the sweep round, named in [mutants.tsv](mutants.tsv)'s last column).
  - **16 stay**, each with a reason below. 13 are EQUIVALENT (no input makes the mutant's behaviour differ from the code's), one is UNREACHABLE (L19, after 4,294,967,295 Plays), one is UNOBSERVABLE (H02, a property of the fold's seed),
    and one is held by a step that is not a suite's (K09, the one line of `SupersonicApp` that hands the editor's Pause to the audio engine; the local handoff's step 5).
- **The 286 were run on the sources and tests of their own stage, the 67 survivors again on the closing tests, and the 19 that were still alive again on the final sources.** The full list was NOT run again on the very last
  commit: the tests added after the closing run (the sweep's cases) were added and never changed, so a mutant the closing tests killed is killed by them still, but that is a reading and not a run. **A spot check ran 25 of the 219 first-run kills (every ninth, D02 to Z18) on the very last sources and tests (`62701b7`; the commits after it change only documents): all 25 are killed** (23 in the `-Werror` tree, and E12 and D23 in the other: `/home/user/w2-evidence/S11/final-spot-check*.txt`). `run_mutants.py run` on the final tree settles the rest.

### The 16 that stay

| Id | Name | Why it stays |
|---|---|---|
| D04 | drive-positional-volume | EQUIVALENT: the same Update sets a placed sound's volume from the distance before any block is mixed |
| D05 | drive-positional-pan | EQUIVALENT: as D04, for the side |
| D08 | drive-invalid-recorded | EQUIVALENT: a voice the engine refused is recorded, and the frame's own loop at the end of the same Update forgets it |
| D11 | drive-stop-keeps-voice | EQUIVALENT: a stopped voice's record is forgotten by the frame's own loop at the end of the same Update |
| D15 | drive-pitch-positional | EQUIVALENT: as D04, for the pitch |
| F18 | tag-length-zero | EQUIVALENT: a length of 0 makes an end that is not past the start, which IsUsable refuses |
| F19 | tag-length-overflow | EQUIVALENT: a start and a length that wrap make an end that is not past the start, which IsUsable refuses |
| H02 | fold-no-domain | UNOBSERVABLE: the fold's domain separation is a property of its seed; nothing compares two folds of different domains, and a value pinned to say so would be a recorded golden |
| I02 | get-known-always | EQUIVALENT: a clip that loads and is valid() has frames |
| K09 | app-sim-pause-dropped | HELD BY A LOCAL STEP: the one line of SupersonicApp that hands the editor's Pause to the audio engine; no suite constructs the app (handoff step 5) |
| L19 | counter-runout-mints | UNREACHABLE: the counter's run-out is 4,294,967,295 Plays |
| L59 | fade-end-late | EQUIVALENT: differs only in the tick an internal flag of an entry that is already over is cleared, which nothing reads |
| T03 | frames-uncapped | EQUIVALENT in effect: a double past 2^64 cast to an integer is undefined; the cap in front of it is what makes the result defined, and here the cast and the clamp after it give the same number. A test would have to rely on the undefined value |
| T29 | finish-twice | EQUIVALENT: no caller reaches finishVoice with a voice that has already finished (each guards on `finished`) |
| T38 | pause-finished-voice | EQUIVALENT: a finished voice cannot be heard to be paused (IsPaused reads false for it either way); T39, the form that can be seen, is killed |
| T46 | setloop-no-rebalance | EQUIVALENT: SetLoop's rebalance has nothing to do, because a loop flag does not change what counts as audible |

## The statement-deletion sweep

Every statement S11 added or touched in the files below is deleted in turn (declarations, a `return` before a closing brace, comments and braces are not candidates), the suites run, and the file is put back. 492 statements:
`AudioLedger.cpp`, `AudioClipInfo.cpp` and `FlacDecode.cpp` (221: files S11 created) in tree A, built with `-Werror`, and `AudioMixer.cpp`, `AudioClip.cpp`, `AudioSystem.cpp`, `AudioEngine.cpp` (the part S11 touched), `ScriptEngine.cpp`
(the audio block), `StateHash.cpp`, `SimulationDriver.cpp`, `PlayMode.cpp`, `RecordingSession.cpp`, `SceneSerializer.cpp` and `TimeTravelDebugger.cpp` (271: the statements S11 added or changed) in tree B, built without it, the two run side by side.

- **First pass (the closing sources, before the sweep's own cases): 492 statements, 389 caught, 100 survived, 3 do not compile.** The three that do not compile (`AudioMixer.cpp:700`, `AudioSystem.cpp:153` and `:161`) are the
  sweep's artefacts: the first statement of an if/else, or a line of a statement of several lines; the behaviour each carries is a named defect's, all killed. 14 more did not compile under `-Werror` in tree A and were run in tree B instead (they are counted by their real result).
- **Second pass (the 100 survivors, on the sources and tests of the sweep's two commits, 920f24f and 62701b7): 59 caught by the cases the survivors asked for, 41 stay.** 32 of the 41 were not run again (an equivalent or an
  unreachable line is no reason to build); 9 were run again and survive. All 41 have a reason below and in [sweep-results.tsv](sweep-results.tsv).
- **The first answer to one survivor was wrong, and rerunning found it.** The case written for a loop that is held under the cap and takes a freed slot at the call that frees it (`AudioMixer.cpp:621` and six like it) passed the
  first time with the statements deleted, because at equal priority the OLDER voice is the held one under the cap, so the case's "held loop" was the playing one. The cases were restructured (the held loop is the lower
  priority) and then killed all seven. A sweep case is not trusted until the statement it was written for has been deleted again.
- **What the sweep found in the code:** nothing (T21 came from the named defects; the sweep's two commits change no behaviour). What it found in the tests: 59 behaviours that no case read, among them the fold of each of the entry's 26 fields (one
  case now moves each in turn), what a fade that has no time does to the fade that was moving, a stop that ends its block at the frame the voice ends, a free slot going to the held loop at the call that frees it and not at the
  next block. They are in `tests/test_audiotransport.cpp`, section "What the statement sweep found (S11)".
- **`AudioLedger::Entry` became public, with a test seam `Entries()`** (the same style as `EngineVoices()`), because the fold's 26 fields cannot be moved one at a time from outside; nothing else reads it.

### The 41 that stay

| Statement | Verdict | Why it stays |
|---|---|---|
| `AudioClip.cpp:72` `error =  + path;` | not run again | UNREACHABLE: a stream that opens and cannot say how large it is |
| `AudioClip.cpp:87` `error =  + path;` | not run again | UNREACHABLE: a read error after the size was read |
| `AudioClip.cpp:327` `if (equals == std::string::npos) return false;` | not run again | EQUIVALENT: a comment with no '=' has `equals` of npos, which is not the name's length |
| `AudioClip.cpp:388` `if (!lengthOk \|\| length == 0 \|\| first > UINT64_MAX - length) return false;` | not run again | EQUIVALENT: a length that is not a number, is zero or wraps makes an end that is not past the start, and IsUsable refuses that |
| `AudioClipInfo.cpp:51` `if (!entry.known) entry.info = Info{};` | not run again | EQUIVALENT: a clip that loads and is valid() has frames (the named defect I02) |
| `AudioEngine.cpp:1014` `if (m_simulationPaused == paused) return;` | not run again | EQUIVALENT: a group's pause that is set again to the state it is in lands without a restart (the mixer says so in SetGroupPaused) |
| `AudioEngine.cpp:1022` `if (group >= AudioGroups::kSlots \|\| m_groupFollowsSimulation[group] == follows) return;` | SURVIVED | UNOBSERVABLE: the guard of an out-of-range group index (as AudioMixer.cpp:675); the case that calls it with 200 is for a sanitizer that sees such a write |
| `AudioLedger.cpp:53` `(void)handle;` | not run again | EQUIVALENT: `(void)handle;` only names the unused half of a structured binding |
| `AudioLedger.cpp:66` `restore.seconds = 0.0f;` | not run again | EQUIVALENT: a Command's `seconds` is 0 until something sets it |
| `AudioLedger.cpp:119` `if (handle == 0) return nullptr;` | not run again | EQUIVALENT: handles start at 1, so the search for 0 finds no entry |
| `AudioLedger.cpp:140` `if (m_next == 0xFFFFFFFFu) return 0;` | not run again | UNREACHABLE: 4,294,967,295 Plays (the named defect L19) |
| `AudioLedger.cpp:152` `entry.loopStart = 0.0;` | not run again | EQUIVALENT: an Entry's loopStart is 0 until something sets it |
| `AudioLedger.cpp:175` `entry.fadeFrom = 0.0f;` | not run again | EQUIVALENT: an Entry's fadeFrom is 0 until something sets it |
| `AudioLedger.cpp:178` `entry.fadePos = 0.0;` | not run again | EQUIVALENT: an Entry's fadePos is 0 until something sets it |
| `AudioLedger.cpp:190` `command.kind = Command::Kind::Play;` | not run again | EQUIVALENT: Kind::Play is the default kind |
| `AudioLedger.cpp:202` `command.kind = Command::Kind::Play;` | not run again | EQUIVALENT: Kind::Play is the default kind |
| `AudioLedger.cpp:221` `entry->stopPos = 0.0;` | not run again | EQUIVALENT: a stop's place is 0 until the first tick moves it, and only an entry that is not yet stopping reaches the line |
| `AudioLedger.cpp:399` `out.U64(static_cast<uint64_t>(m_entries.size()));` | not run again | EQUIVALENT: the number of entries is folded beside the sum of their hashes; a different count with the same sum is a collision of the hash |
| `AudioMixer.cpp:38` `if (p >= length) return to;` | not run again | EQUIVALENT: a fade is completed by the block that reaches its length, so a position past it is never asked for, and at it the formula is exactly `to` |
| `AudioMixer.cpp:181` `voice.loopStart = 0.0;` | not run again | EQUIVALENT: a Voice's loopStart is 0 until something sets it |
| `AudioMixer.cpp:192` `voice.fade.from = 0.0f;` | not run again | EQUIVALENT: a Fade's `from` is 0 until something sets it |
| `AudioMixer.cpp:308` `it->fade.stopAtEnd = false;` | not run again | EQUIVALENT: `stopAtEnd` is read only where `fade.active` is, and every place that starts a fade sets it |
| `AudioMixer.cpp:422` `v->fade.stopAtEnd = false;` | not run again | EQUIVALENT: as :308 |
| `AudioMixer.cpp:514` `if (voice.finished) return;` | not run again | EQUIVALENT: no caller reaches finishVoice with a voice that has finished (the named defect T29) |
| `AudioMixer.cpp:582` `rebalance();` | not run again | EQUIVALENT: a loop flag does not change what counts as audible, so SetLoop never frees a slot (the named defect T46) |
| `AudioMixer.cpp:618` `v->fade.stopAtEnd = false;` | not run again | EQUIVALENT: as :308 |
| `AudioMixer.cpp:641` `v->fade.active = false;` | SURVIVED | EQUIVALENT: the voice is finished on the next line and a finished voice is out of every read |
| `AudioMixer.cpp:642` `v->fade.stopAtEnd = false;` | SURVIVED | EQUIVALENT: as :641 and :308 |
| `AudioMixer.cpp:646` `return;` | SURVIVED | EQUIVALENT: the fall-through makes a fade on a finished voice, which nothing advances or reads |
| `AudioMixer.cpp:652` `fade.to = 0.0f;` | SURVIVED | EQUIVALENT: a Fade's `to` is 0 until something sets it |
| `AudioMixer.cpp:675` `if (group >= AudioGroups::kSlots) return;` | SURVIVED | UNOBSERVABLE: the guard of an out-of-range group index; without it the write lands past a table inside the mixer and nothing reads there (no sanitizer sees an overflow inside one object) |
| `AudioMixer.cpp:723` `if (group == AudioGroups::Master) return false;` | SURVIVED | EQUIVALENT: for Master the lines below it read the same ramp as the line above |
| `AudioMixer.cpp:822` `voice.fade.stopAtEnd = false;` | SURVIVED | EQUIVALENT: as :308 |
| `AudioSystem.cpp:100` `continue;` | not run again | EQUIVALENT: a SetGroupVolume command carries handle 0, which the table of voices never holds |
| `AudioSystem.cpp:115` `params.volume = std::clamp(made.volume * spatial.gain, 0.0f, 1.0f);` | not run again | EQUIVALENT: the same Update sets the placed sound's volume from the distance before any block is mixed |
| `AudioSystem.cpp:116` `params.pan = spatial.pan;` | not run again | EQUIVALENT: as :115, for the side |
| `AudioSystem.cpp:118` `made.pan = spatial.pan;` | not run again | EQUIVALENT: as :115, for the side |
| `AudioSystem.cpp:125` `continue;` | not run again | EQUIVALENT: it falls into `case Kind::Play: break;` |
| `AudioSystem.cpp:138` `voices.erase(found);` | SURVIVED | EQUIVALENT: the frame's own loop, at the end of the same Update, forgets a voice the engine no longer plays |
| `AudioSystem.cpp:158` `break;` | not run again | EQUIVALENT: it falls into the case that breaks |
| `FlacDecode.cpp:143` `reason = ;` | not run again | UNREACHABLE: an allocation failure while decoding |

Two statements are worth a word. `AudioEngine.cpp:1022` and `AudioMixer.cpp:675` are the guard of an out-of-range group index: without it the write lands past a table inside the mixer and nothing reads there, so only a
sanitizer sees it, and `testAnEngineWithNoDeviceTakesTheGroupAndLoopCallsAndAnImpossibleGroupIsNone` calls it with 200 for that. `AudioSystem.cpp:138` is the one place where the engine half's `voices.erase(found)` is the
statement a reader would expect to matter: the frame's final loop forgets a voice the engine no longer plays in the same `Update`, so the erase is redundant.

## What neither of them reads

- **The device backends.** The ALSA thread, the AAudio callback, the CoreAudio render callback and the XAudio2 device are run by no suite here or anywhere: no machine of the cloud's has a sound card or a Windows SDK. The
  transport is the mixer's, which every backend pulls through, so the numbers are held; whether a backend pulls it correctly after a Pause is the local handoff's.
- **Windows, Android, macOS and iOS code** of the card is written and not built (no MSVC, no NDK, no Xcode here).
- **The app's line that hands the editor's Pause to the engine** (K09): no suite constructs `SupersonicApp`; the local handoff's step 5 reads it.
- **Anything audible.** A fade of 128 frames, a seam at a pause or a loop point is a number that the suites hold; whether it is click-free in a room is ears (`tests/audio_listen_host.cpp` plays the passes a person is to listen to).
- **The stb_vorbis damaged-Ogg finding** (a file the decoder reads past, recorded in the handoff) is not a mutant and is not held.

## The named defects, table

Verdicts are the suites that failed. "Killed in the first run" is a defect the first complete run already failed; the closing run is the run of the 67 that survived it, on the closing sources and tests, and its last column
names the case where the sweep round answered one.

| Id | Name | File | What it breaks | First run | Closing run |
|---|---|---|---|---|---|
| D01 | drive-no-attach | AudioSystem.cpp | the ledger is not told an engine is there | SURVIVED | killed test_audiotransport |
| D02 | drive-no-orphans | AudioSystem.cpp | the voices of a reset ledger play on | killed test_audiotransport | - |
| D03 | drive-groupgain-step | AudioSystem.cpp | a group fade is a step | SURVIVED | killed test_audiotransport |
| D04 | drive-positional-volume | AudioSystem.cpp | a positional one-shot ignores distance | SURVIVED | SURVIVED (stays) |
| D05 | drive-positional-pan | AudioSystem.cpp | a positional one-shot starts centred | SURVIVED | SURVIVED (stays) |
| D06 | drive-positional-fadein | AudioSystem.cpp | a positional one-shot fades in from silence (not heard from where it is) | SURVIVED | killed test_audiotransport |
| D07 | drive-play-not-recorded | AudioSystem.cpp | a handle is not tied to its engine voice, so nothing after Play reaches it | killed test_audiotransport | - |
| D08 | drive-invalid-recorded | AudioSystem.cpp | a Play the engine refused is recorded as a voice | SURVIVED | SURVIVED (stays) |
| D09 | drive-stop-fade-is-stop | AudioSystem.cpp | a stop with a time is a cut | SURVIVED | killed test_audiotransport |
| D10 | drive-stopping-flag | AudioSystem.cpp | a sound that is stopping can still be turned up or panned | SURVIVED | killed test_audiotransport |
| D11 | drive-stop-keeps-voice | AudioSystem.cpp | a stopped sound keeps its entry in the engine's table | SURVIVED | SURVIVED (stays) |
| D12 | drive-volume-not-recorded | AudioSystem.cpp | the volume of a sound is not remembered for its next positional update | killed test_audiotransport | - |
| D13 | drive-volume-positional | AudioSystem.cpp | a positional sound's volume is set flat, ignoring distance | SURVIVED | killed test_audiotransport |
| D14 | drive-volume-fade-step | AudioSystem.cpp | a volume fade is a step | killed test_audiotransport | - |
| D15 | drive-pitch-positional | AudioSystem.cpp | a positional sound's pitch is set at its flat volume | SURVIVED | SURVIVED (stays) |
| D16 | drive-pause-swapped | AudioSystem.cpp | pause and resume are swapped | killed test_audiotransport | - |
| D17 | drive-seek-dropped | AudioSystem.cpp | a seek never reaches the engine | killed test_audiotransport | - |
| D18 | drive-no-sweep | AudioSystem.cpp | the table of engine voices never shrinks | killed test_audiotransport | - |
| D19 | drive-stopping-follows | AudioSystem.cpp | a positional sound that is stopping has its volume set from under its fade | SURVIVED | killed test_audiotransport |
| D20 | drive-positional-flat | AudioSystem.cpp | a positional sound's volume does not follow the listener | killed test_audiotransport | - |
| D22 | detach-dropped | AudioSystem.cpp | a ledger is not told its engine went away | killed test_audiotransport | - |
| D23 | drive-not-called | AudioSystem.cpp | AudioSystem::Update never answers the ledger | killed test_audiotransport | - |
| E01 | pause-is-resume | AudioEngine.cpp | PauseVoice resumes | killed test_audiotransport | - |
| E02 | resume-is-pause | AudioEngine.cpp | ResumeVoice pauses | killed test_audiotransport | - |
| E03 | seek-always-true | AudioEngine.cpp | SeekVoice says yes to a seek the mixer refused | killed test_audiotransport | - |
| E04 | setloop-path-record | AudioEngine.cpp | the engine forgets that a voice loops (a component's own flag undoes it next frame) | killed test_audiotransport | - |
| E05 | looppoints-swapped | AudioEngine.cpp | loop points go to the mixer swapped | killed test_audiotransport | - |
| E06 | fade-shape-lost | AudioEngine.cpp | FadeVoice is always linear | SURVIVED | killed test_audiotransport |
| E07 | position-unavailable-zero | AudioEngine.cpp | a position with no device reads 0, not "none" | SURVIVED | killed test_audiotransport |
| E08 | duration-unavailable-zero | AudioEngine.cpp | a duration with no device reads 0, not "none" | SURVIVED | killed test_audiotransport |
| E09 | pollevents-empty | AudioEngine.cpp | events are never delivered | killed test_audiotransport | - |
| E10 | grouppause-and | AudioEngine.cpp | a group is paused only when both reasons hold | killed test_audiotransport | - |
| E11 | grouppause-ignores-follow | AudioEngine.cpp | the simulation's pause stops Music and Ui | killed test_audiotransport | - |
| E12 | setgrouppaused-not-stored | AudioEngine.cpp | an explicit pause is not remembered, so the simulation's resume undoes it | killed test_audiotransport | - |
| E14 | groupgain-step | AudioEngine.cpp | SetGroupGain ignores its time | killed test_audiotransport | - |
| E16 | simpause-wrong-groups | AudioEngine.cpp | the simulation's pause is applied to the groups that do not follow it | killed test_audiotransport | - |
| E17 | follows-not-applied | AudioEngine.cpp | changing who follows the simulation does not take effect until it next changes | killed test_audiotransport | - |
| E19 | remember-loop-dropped | AudioEngine.cpp | a clip the game adds does not tell the ledger its loop | killed test_audiotransport | - |
| E20 | forget-dropped | AudioEngine.cpp | a clip that is reloaded keeps its old length in the ledger | killed test_audiotransport | - |
| E21 | addclip-not-remembered | AudioEngine.cpp | a clip added by name is not known to the ledger | killed test_audiotransport | - |
| E22 | loadclip-not-remembered | AudioEngine.cpp | a clip loaded by path is not known to the ledger | killed test_audiotransport | - |
| E23 | replaceclip-not-remembered | AudioEngine.cpp | a clip that is replaced keeps the old length in the ledger | killed test_audiotransport | - |
| E24 | remember-frames-zero | AudioEngine.cpp | every clip the engine remembers is unreadable to the ledger | killed test_audiotransport | - |
| F01 | usable-empty | AudioClip.cpp | a loop of no length is usable | killed test_audio | - |
| F02 | usable-past | AudioClip.cpp | a loop one frame past the clip is usable | killed test_audio | - |
| F03 | usable-whole | AudioClip.cpp | a loop covering the whole clip is a loop | killed test_audio | - |
| F04 | smpl-short | AudioClip.cpp | a chunk with no room for a loop is read past its end | killed test_audio | - |
| F05 | smpl-no-loops | AudioClip.cpp | a chunk that says it has no loops has one | killed test_audio | - |
| F06 | smpl-any-type | AudioClip.cpp | a ping-pong loop is played forward | killed test_audio | - |
| F07 | smpl-end-exclusive | AudioClip.cpp | the stored end is read as exclusive | killed test_audio | - |
| F08 | smpl-start-wrong | AudioClip.cpp | the loop starts at the cue id | killed test_audio | - |
| F09 | tag-leading-space | AudioClip.cpp | a value with spaces before it is refused | killed test_audio | - |
| F10 | tag-trailing-space | AudioClip.cpp | a value with spaces after it is refused | killed test_audio | - |
| F11 | tag-nondigit | AudioClip.cpp | a colon is a digit | SURVIVED | killed test_audio |
| F12 | tag-overflow | AudioClip.cpp | a number that overflows wraps | SURVIVED | killed test_audio |
| F13 | tag-case | AudioClip.cpp | a tag name in lower case is not found | killed test_audio | - |
| F14 | tag-prefix | AudioClip.cpp | LOOPSTARTX is LOOPSTART | killed test_audio | - |
| F15 | tag-last-start-wins | AudioClip.cpp | the last LOOPSTART wins, not the first | killed test_audio | - |
| F16 | tag-last-length-wins | AudioClip.cpp | the last LOOPLENGTH wins, not the first | killed test_audio | - |
| F17 | tag-bad-start-zero | AudioClip.cpp | a LOOPSTART that is not a number is 0 | SURVIVED | killed test_audio |
| F18 | tag-length-zero | AudioClip.cpp | a LOOPLENGTH of 0 is an empty loop, not none | SURVIVED | SURVIVED (stays) |
| F19 | tag-length-overflow | AudioClip.cpp | a start plus a length that overflows wraps into a valid loop | SURVIVED | SURVIVED (stays) |
| F20 | tag-length-absent | AudioClip.cpp | no LOOPLENGTH is an empty loop | killed test_audio | - |
| F21 | ogg-tags-not-read | AudioClip.cpp | an Ogg's loop tags are never read | killed test_audio | - |
| F22 | wav-smpl-not-read | AudioClip.cpp | a WAV's smpl chunk is never read | killed test_audio | - |
| F23 | wav-smpl-last-wins | AudioClip.cpp | the last smpl chunk wins, not the first | SURVIVED | killed test_audio |
| F24 | wav-24-refused | AudioClip.cpp | a 24-bit WAV is refused | killed test_audio | - |
| F25 | flac-id3-ignored | FlacDecode.cpp | a FLAC behind an ID3 tag does not open | killed test_audio | - |
| F26 | flac-id3-footer | FlacDecode.cpp | an ID3 tag with a footer is skipped short | SURVIVED | killed test_audio |
| F27 | flac-id3-unsafe | FlacDecode.cpp | a tag with a size byte over 127 is skipped by a wrong size | SURVIVED | killed test_audio |
| F28 | flac-id3-past | FlacDecode.cpp | a tag past the end of the file is skipped into nothing | SURVIVED | killed test_audio |
| F29 | flac-nothing-after-tag | FlacDecode.cpp | a file that is only a tag is opened empty | SURVIVED | killed test_audio |
| F30 | flac-channels | FlacDecode.cpp | a FLAC of three channels is decoded as a stereo clip | killed test_audio | - |
| F31 | flac-rate-zero | FlacDecode.cpp | a FLAC with no rate is a clip with no rate | killed test_audio | - |
| F32 | flac-bits-16 | FlacDecode.cpp | a 16-bit FLAC is decoded to 24 bits | killed test_audio | - |
| F33 | flac-bits-24-always | FlacDecode.cpp | a 24-bit FLAC is cut to 16 bits | killed test_audio | - |
| F34 | flac-cap-off-by-one | FlacDecode.cpp | a clip of exactly the cap is refused | killed test_audio | - |
| F35 | flac-cap-dropped | FlacDecode.cpp | a FLAC is decoded past the cap | killed test_audio | - |
| F36 | flac-empty-ok | FlacDecode.cpp | a FLAC with no whole frame is an empty clip | killed test_audio | - |
| F37 | flac-16-byte-order | FlacDecode.cpp | the low byte of a 16-bit sample is the high one | killed test_audio | - |
| F38 | flac-24-low-dropped | FlacDecode.cpp | the low byte of a 24-bit sample is lost | killed test_audio | - |
| F39 | flac-size-limit | FlacDecode.cpp | a file past INT_MAX is handed to dr_flac | SURVIVED | killed test_audio |
| F40 | flac-null | FlacDecode.cpp | a null buffer is read | SURVIVED | killed test_audio |
| F41 | clip-loop-needs-end | AudioClip.hpp | a clip with zero loop points has a loop (of nothing) | killed test_audio | - |
| F42 | clip-loop-past | AudioClip.hpp | a loop past the end of the clip is a loop | killed test_audiotransport | - |
| F43 | clip-frames-mono | AudioClip.hpp | a stereo clip is twice as long | killed test_audio | - |
| H01 | fold-always | StateHash.cpp | a registry with an unused ledger hashes differently from one with none | killed test_audiotransport | - |
| H02 | fold-no-domain | StateHash.cpp | the ledger's fold is not domain-separated | SURVIVED | SURVIVED (stays) |
| H03 | fold-not-mixed-in | StateHash.cpp | the ledger is folded and never reaches the hash | killed test_audiotransport | - |
| I01 | get-loop-dropped | AudioClipInfo.cpp | a clip read from a file has no loop for the ledger | killed test_audiotransport | - |
| I02 | get-known-always | AudioClipInfo.cpp | a clip of no frames is known | SURVIVED | SURVIVED (stays) |
| I04 | get-cached-known | AudioClipInfo.cpp | a cached unreadable file reads as known | killed test_audiotransport | - |
| I05 | remember-known-always | AudioClipInfo.cpp | a remembered clip of no frames is known | killed test_audiotransport | - |
| I06 | remember-keeps-info | AudioClipInfo.cpp | a remembered clip of no frames keeps its other numbers | killed test_audiotransport | - |
| I07 | remember-loop-unchecked | AudioClipInfo.cpp | a loop that does not fit the clip is remembered | killed test_audiotransport | - |
| I08 | forget-dropped | AudioClipInfo.cpp | a forgotten clip is still known | killed test_audiotransport | - |
| I09 | clear-dropped | AudioClipInfo.cpp | Clear forgets nothing | killed test_audiotransport | - |
| K01 | hook-runs-held | SimulationDriver.cpp | the ledger advances through a held tick | killed test_audiotransport | - |
| K02 | hook-removed | SimulationDriver.cpp | the driver never ticks the ledger | killed test_audiotransport | - |
| K04 | hook-no-time | SimulationDriver.cpp | the driver ticks the ledger by nothing | killed test_audiotransport | - |
| K05 | playmode-no-reset | PlayMode.cpp | Play keeps the sounds of edit mode | killed test_audiotransport | - |
| K06 | recording-no-reset | RecordingSession.cpp | a recording starts from a used ledger | killed test_audiotransport | - |
| K07 | sceneload-no-reset | SceneSerializer.cpp | a scene load keeps the last scene's sounds and counter | killed test_audiotransport | - |
| K08 | rewind-no-reset | TimeTravelDebugger.cpp | a rewind keeps the sounds the undone ticks made | killed test_audiotransport | - |
| K09 | app-sim-pause-dropped | SupersonicApp.cpp | the editor's Pause does not reach the sound | SURVIVED | SURVIVED (stays) |
| L02 | for-ignores-engine | AudioLedger.cpp | a ledger made after the engine does not queue commands for it | killed test_audiotransport | - |
| L03 | reset-keeps-entries | AudioLedger.cpp | a reset leaves the sounds of the last scene | killed test_audiotransport | - |
| L04 | reset-keeps-counter | AudioLedger.cpp | handles do not count from 1 again after a reset | killed test_audiotransport | - |
| L05 | reset-no-orphans | AudioLedger.cpp | the engine voices of a reset ledger play on | killed test_audiotransport | - |
| L06 | reset-keeps-commands | AudioLedger.cpp | commands queued before a reset reach the engine after it | SURVIVED | killed test_audiotransport |
| L07 | reset-keeps-group-target | AudioLedger.cpp | a reset leaves a group at the volume the last scene set | killed test_audiotransport | - |
| L08 | reset-no-restore | AudioLedger.cpp | a reset does not take the engine's groups back to full | killed test_audiotransport | - |
| L09 | reset-restore-always | AudioLedger.cpp | a reset queues a restore for all sixteen groups | SURVIVED | killed test_audiotransport |
| L11 | tick-does-nothing | AudioLedger.cpp | the ledger's clock never moves | killed test_audiotransport | - |
| L12 | detach-keeps-orphans | AudioLedger.cpp | a detached engine is later told to stop voices it no longer has | SURVIVED | killed test_audiotransport |
| L13 | queue-off-by-one | AudioLedger.cpp | the command queue holds one more than its bound | killed test_audiotransport | - |
| L14 | queue-drop-uncounted | AudioLedger.cpp | a dropped command is not counted | killed test_audiotransport | - |
| L15 | queue-without-engine | AudioLedger.cpp | commands pile up in a ledger with no engine | killed test_audiotransport | - |
| L17 | full-off-by-one | AudioLedger.cpp | the ledger holds one more than its bound | killed test_audiotransport | - |
| L18 | full-warns-always | AudioLedger.cpp | a full ledger warns on every call | killed test_audiotransport | - |
| L19 | counter-runout-mints | AudioLedger.cpp | a counter that has run out wraps | SURVIVED | SURVIVED (stays) |
| L20 | zero-rate-has-frames | AudioLedger.cpp | a clip with no rate has a length in frames and no unit | killed test_audiotransport | - |
| L21 | positional-loops | AudioLedger.cpp | a positional one-shot loops in the ledger and is a one-shot in the engine | killed test_audiotransport | - |
| L22 | clip-loop-ignored | AudioLedger.cpp | the ledger loops the whole clip where the voice loops the clip's loop | killed test_audiotransport | - |
| L23 | clip-loop-start-zero | AudioLedger.cpp | the ledger wraps to the top of the clip, not to the loop start | killed test_audiotransport | - |
| L24 | pitch-unclamped | AudioLedger.cpp | a pitch of 100 is not clamped as the mixer clamps it | killed test_audiotransport | - |
| L25 | group-default-master | AudioLedger.cpp | a group that is none lands in Master | SURVIVED | killed test_audiotransport |
| L26 | volume-unclamped | AudioLedger.cpp | a volume of 3 is kept | SURVIVED | killed test_audiotransport |
| L27 | delay-ignored | AudioLedger.cpp | a scheduled start counts from the first tick | killed test_audiotransport | - |
| L28 | offset-ignored | AudioLedger.cpp | a start offset is ignored | killed test_audiotransport | - |
| L29 | offset-unclamped | AudioLedger.cpp | an offset past the clip is kept | killed test_audiotransport | - |
| L30 | fadein-ignored | AudioLedger.cpp | a fade-in is not counted | killed test_audiotransport | - |
| L31 | fadein-keeps-volume | AudioLedger.cpp | a fading-in sound reads as at full volume at once | killed test_audiotransport | - |
| L32 | playat-loop-kept | AudioLedger.cpp | a positional one-shot is told to loop | killed test_audiotransport | - |
| L33 | playat-not-positional | AudioLedger.cpp | the engine plays a positional one-shot as a flat one | killed test_audiotransport | - |
| L34 | stop-after-stopnow | AudioLedger.cpp | a stop after a stop queues a second command | SURVIVED | killed test_audiotransport |
| L35 | stop-fade-restarts | AudioLedger.cpp | a second stop with a time restarts the fade | killed test_audiotransport | - |
| L36 | stop-now-not-set | AudioLedger.cpp | a stop with no time leaves the sound going | killed test_audiotransport | - |
| L37 | stop-length-lost | AudioLedger.cpp | a stop with a time ends at once | killed test_audiotransport | - |
| L38 | stop-command-no-time | AudioLedger.cpp | the engine is told to stop at once what the ledger fades out | SURVIVED | killed test_audiotransport |
| L39 | setvolume-while-stopping | AudioLedger.cpp | a sound that is stopping can be turned back up | killed test_audiotransport | - |
| L40 | setvolume-unclamped | AudioLedger.cpp | a volume of 3 is kept | killed test_audiotransport | - |
| L41 | setvolume-repeat-restarts | AudioLedger.cpp | a fade to the same target repeated every tick never lands | killed test_audiotransport | - |
| L42 | setvolume-same-queues | AudioLedger.cpp | a fade to the level it is at queues a command | SURVIVED | killed test_audiotransport |
| L43 | setvolume-from-zero | AudioLedger.cpp | a fade starts from silence | killed test_audiotransport | - |
| L44 | setvolume-step-keeps-fade | AudioLedger.cpp | a volume set with no time does not cancel the fade running | killed test_audiotransport | - |
| L45 | setpitch-unclamped | AudioLedger.cpp | a pitch of 100 is not clamped | SURVIVED | killed test_audiotransport |
| L46 | pause-repeat-queues | AudioLedger.cpp | a pause repeated every tick queues a command each time | SURVIVED | killed test_audiotransport |
| L47 | seek-nan | AudioLedger.cpp | a NaN seek is a seek | killed test_audiotransport | - |
| L48 | seek-unclamped | AudioLedger.cpp | a seek past the end or before the start is kept | killed test_audiotransport | - |
| L49 | seek-loop-end | AudioLedger.cpp | a seek to the end of a loop leaves the cursor at the clip's end (finishes a loop) | killed test_audiotransport | - |
| L50 | groupvol-nan | AudioLedger.cpp | a NaN group volume is kept | killed test_audiotransport | - |
| L51 | groupvol-unclamped | AudioLedger.cpp | a group volume of 3 is kept | SURVIVED | killed test_audiotransport |
| L52 | groupvol-not-stored | AudioLedger.cpp | the ledger does not remember a group volume (the hash and the reset cannot see it) | killed test_audiotransport | - |
| L53 | isplaying-after-finish | AudioLedger.cpp | a sound that ended is still playing for a tick | killed test_audiotransport | - |
| L54 | finished-stays | AudioLedger.cpp | a finished sound reads as finished for ever, not for one tick | killed test_audiotransport | - |
| L55 | zero-length-never-ends | AudioLedger.cpp | a sound of no length never ends | killed test_audiotransport | - |
| L56 | paused-advances | AudioLedger.cpp | a paused sound goes on ending | killed test_audiotransport | - |
| L57 | delay-free | AudioLedger.cpp | a delay costs no time (the sound starts early by the delay) | killed test_audiotransport | - |
| L58 | fade-ignores-pause | AudioLedger.cpp | a fade goes on while the sound is paused | killed test_audiotransport | - |
| L59 | fade-end-late | AudioLedger.cpp | a fade lands a tick late on an exact boundary | SURVIVED | SURVIVED (stays) |
| L60 | fade-interp-wrong | AudioLedger.cpp | a fade in progress reads as its position in seconds | killed test_audiotransport | - |
| L61 | stop-ignores-pause | AudioLedger.cpp | a stop fade goes on while the sound is paused | killed test_audiotransport | - |
| L62 | stop-end-late | AudioLedger.cpp | a stop lands a tick late on an exact boundary | killed test_audiotransport | - |
| L63 | pitch-ignored | AudioLedger.cpp | pitch does not shorten a sound | killed test_audiotransport | - |
| L64 | wrap-to-start-not-minus-span | AudioLedger.cpp | a wrap loses the part of a tick past the loop end | killed test_audiotransport | - |
| L65 | wrap-uncapped | AudioLedger.cpp | a huge step spins for as long as it takes | SURVIVED | killed test_audiotransport |
| L66 | wrap-fallback-dropped | AudioLedger.cpp | a step of more wraps than the cap leaves the position past the loop | SURVIVED | killed test_audiotransport |
| L67 | oneshot-end-late | AudioLedger.cpp | a one-shot ends a tick late on an exact boundary | killed test_audiotransport | - |
| L68 | active-ignores-counter | AudioLedger.cpp | a ledger that minted handles and holds none hashes as one never used | killed test_audiotransport | - |
| L69 | active-ignores-fade | AudioLedger.cpp | a group fade at full volume is invisible to the hash | SURVIVED | killed test_audiotransport |
| T01 | seconds-nan-not-zero | AudioMixer.cpp | a NaN time is rounded and cast to an integer | killed test_audiotransport | - |
| T02 | round-is-floor | AudioMixer.cpp | a time lands one frame early where rounding goes up | killed test_audiotransport | - |
| T03 | frames-uncapped | AudioMixer.cpp | a time of a billion years is not capped | SURVIVED | SURVIVED (stays) |
| T04 | ramp-cap-wide | AudioMixer.cpp | a ramp of a huge time wraps its 32-bit length | SURVIVED | killed test_audiotransport |
| T05 | equal-power-up-linear | AudioMixer.cpp | an equal-power fade up is linear | killed test_audiotransport | - |
| T06 | equal-power-down-linear | AudioMixer.cpp | an equal-power fade down is linear | killed test_audiotransport | - |
| T07 | linear-fade-squared | AudioMixer.cpp | a linear fade is curved | killed test_audiotransport | - |
| T10 | add-starts-paused | AudioMixer.cpp | a new voice is paused | killed test_audiotransport | - |
| T11 | add-delay-ignored | AudioMixer.cpp | a scheduled start starts at once | killed test_audiotransport | - |
| T12 | add-offset-ignored | AudioMixer.cpp | a start offset is ignored | killed test_audiotransport | - |
| T13 | add-offset-unclamped | AudioMixer.cpp | an offset past the clip is left past the clip | SURVIVED | killed test_audiotransport |
| T14 | add-clip-loop-ignored | AudioMixer.cpp | the clip's own loop is never given to a voice | killed test_audiotransport | - |
| T15 | add-clip-loop-start-zero | AudioMixer.cpp | a clip's loop starts at the top | killed test_audiotransport | - |
| T16 | add-clip-loop-end-whole | AudioMixer.cpp | a clip's loop ends at the end of the clip | killed test_audiotransport | - |
| T17 | add-fadein-skipped | AudioMixer.cpp | a fade-in is not made | killed test_audiotransport | - |
| T18 | add-fadein-from-volume | AudioMixer.cpp | a fade-in starts at full volume | killed test_audiotransport | - |
| T19 | add-offset-at-end-plays | AudioMixer.cpp | a one-shot started at its end plays a frame | SURVIVED | killed test_audiotransport |
| T20 | target-gain-ignores-fade | AudioMixer.cpp | a voice fading in from 0 counts as silent to the cap | killed test_audiotransport | - |
| T21 | take-unpause-dropped | AudioMixer.cpp | a paused voice the cap takes from stays frozen under its fade | SURVIVED | killed test_audiotransport |
| T22 | params-fade-stays-dropped | AudioMixer.cpp | a repeated parameter write cancels the fade it repeats | killed test_audiotransport | - |
| T23 | params-keep-fade | AudioMixer.cpp | a different volume does not cancel a running fade | killed test_audiotransport | - |
| T24 | stats-events-dropped-zero | AudioMixer.cpp | the dropped-event count is never reported | killed test_audiotransport | - |
| T25 | event-from-dying | AudioMixer.cpp | a voice the cap took says what happens to it | SURVIVED | killed test_audiotransport |
| T26 | event-queue-off-by-one | AudioMixer.cpp | the queue holds one more than its bound | killed test_audiotransport | - |
| T27 | event-drop-newest | AudioMixer.cpp | a full queue keeps the oldest events and loses the newest | SURVIVED | killed test_audiotransport |
| T28 | event-drop-not-counted | AudioMixer.cpp | a dropped event is not counted | killed test_audiotransport | - |
| T29 | finish-twice | AudioMixer.cpp | a voice that finishes again says so again | SURVIVED | SURVIVED (stays) |
| T30 | finish-silent | AudioMixer.cpp | a voice finishes without an event | killed test_audiotransport | - |
| T31 | current-volume-ignores-fade | AudioMixer.cpp | a fade that starts from a fade starts from the old target | killed test_audiotransport | - |
| T32 | take-events-keeps | AudioMixer.cpp | the events are delivered again | killed timeout | - |
| T33 | take-events-empty | AudioMixer.cpp | the events are counted and not delivered | killed test_audiotransport | - |
| T34 | pause-always-steps | AudioMixer.cpp | a pause is a step (a click) | killed test_audiotransport | - |
| T35 | pause-repeat-restarts | AudioMixer.cpp | a pause called every frame restarts its ramp and never lands | killed test_audiotransport | - |
| T36 | resume-repeat-restarts | AudioMixer.cpp | a resume called every frame restarts its ramp | killed test_audiotransport | - |
| T37 | resume-always-steps | AudioMixer.cpp | a resume is a step (a click) | killed test_audiotransport | - |
| T38 | pause-finished-voice | AudioMixer.cpp | a finished voice can be paused | SURVIVED | SURVIVED (stays) |
| T39 | is-paused-finished | AudioMixer.cpp | a finished voice that was paused reads as paused | SURVIVED | killed test_audiotransport |
| T40 | seek-nan-accepted | AudioMixer.cpp | a NaN seek is a seek | killed test_audiotransport | - |
| T41 | seek-negative | AudioMixer.cpp | a negative seek puts the cursor before the start | killed test_audiotransport | - |
| T42 | seek-end-oneshot-unfinished | AudioMixer.cpp | a one-shot sought to its end plays on | killed test_audiotransport | - |
| T43 | seek-loop-to-start | AudioMixer.cpp | a loop sought past its end lands at its start, not at the loop end the voice wraps at | killed test_audiotransport | - |
| T44 | seek-not-applied | AudioMixer.cpp | a seek moves nothing | killed test_audiotransport | - |
| T45 | seek-finished-voice | AudioMixer.cpp | a finished voice can be sought | killed test_audiotransport | - |
| T46 | setloop-no-rebalance | AudioMixer.cpp | a voice turned into a loop does not take the slot it needs | SURVIVED | SURVIVED (stays) |
| T47 | setloop-ignored | AudioMixer.cpp | the loop flag does not change | killed test_audiotransport | - |
| T48 | looppoints-nan | AudioMixer.cpp | a NaN loop point is stored | killed test_audiotransport | - |
| T49 | looppoints-start-negative | AudioMixer.cpp | a negative loop start is kept | killed test_audiotransport | - |
| T50 | looppoints-end-zero | AudioMixer.cpp | an end of zero is an empty loop, not the whole clip | killed test_audiotransport | - |
| T51 | looppoints-end-past | AudioMixer.cpp | an end past the clip is kept | killed test_audiotransport | - |
| T52 | looppoints-empty-keeps | AudioMixer.cpp | an empty loop leaves the old loop in place | SURVIVED | killed test_audiotransport |
| T53 | looppoints-empty-allowed | AudioMixer.cpp | a loop of no length is accepted (a division by zero at the wrap) | killed test_audiotransport | - |
| T54 | fadeto-unclamped | AudioMixer.cpp | a fade to 3 is louder than full | SURVIVED | killed test_audiotransport |
| T55 | fadeto-repeat-restarts | AudioMixer.cpp | a fade repeated every frame never lands | killed test_audiotransport | - |
| T56 | fadeto-repeat-ignores-shape | AudioMixer.cpp | a fade to the same level in another shape is swallowed | SURVIVED | killed test_audiotransport |
| T57 | fadeto-zero-silent | AudioMixer.cpp | a fade of no time says nothing | killed test_audiotransport | - |
| T58 | fadeto-zero-no-set | AudioMixer.cpp | a fade of no time does not set the volume | killed test_audiotransport | - |
| T59 | fadeto-from-target | AudioMixer.cpp | a fade starts where it ends | killed test_audiotransport | - |
| T60 | fadeto-shape-lost | AudioMixer.cpp | every fade is linear | killed test_audiotransport | - |
| T61 | fadeto-keeps-stopping | AudioMixer.cpp | a fade to a level after a stop-fade still stops the voice at its end | killed test_audiotransport | - |
| T62 | stop-repeat-restarts | AudioMixer.cpp | a second stop with a time restarts the first | killed test_audiotransport | - |
| T63 | stop-zero-no-finish | AudioMixer.cpp | a stop with no time leaves the voice playing | killed test_audiotransport | - |
| T64 | stop-fade-no-stopatend | AudioMixer.cpp | a stop with a fade fades to silence and plays on | killed test_audiotransport | - |
| T65 | stop-fade-to-half | AudioMixer.cpp | a stop fades to half, not to silence | killed test_audiotransport | - |
| T66 | position-unclamped | AudioMixer.cpp | a position past the clip is reported | SURVIVED | killed test_audiotransport |
| T67 | duration-in-frames | AudioMixer.cpp | the duration is in frames | killed test_audiotransport | - |
| T69 | grouppause-repeat-restarts | AudioMixer.cpp | a group pause repeated every frame never lands | SURVIVED | killed test_audiotransport |
| T70 | grouppause-first-ramps | AudioMixer.cpp | a pause before the first block ramps | killed test_audiotransport | - |
| T71 | grouppause-nan-time-step | AudioMixer.cpp | a NaN pause time is a step, not the default ramp | killed test_audiotransport | - |
| T73 | grouppaused-inverted | AudioMixer.cpp | IsGroupPaused answers the opposite | killed test_audiotransport | - |
| T74 | groupgain-ramp-one-frame | AudioMixer.cpp | a group gain with no time is a step | killed test_audiotransport | - |
| T75 | groupgain-nan-time | AudioMixer.cpp | a NaN group gain time is a one-frame ramp | killed test_audiotransport | - |
| T76 | pausechain-no-master | AudioMixer.cpp | Master's pause does not reach a group's voices | killed test_audiotransport | - |
| T77 | pausechain-master-squared | AudioMixer.cpp | a Master voice's pause ramp is applied twice | SURVIVED | killed test_audiotransport |
| T78 | frozen-master-never | AudioMixer.cpp | Master's pause never freezes a voice | SURVIVED | killed test_audiotransport |
| T79 | frozen-own-early | AudioMixer.cpp | a group freezes its voices as soon as it starts to pause | killed test_audiotransport | - |
| T80 | pausesopen-ignores-voice | AudioMixer.cpp | a voice that is pausing takes the silent fast path | killed test_audiotransport | - |
| T81 | silent-ignores-fade | AudioMixer.cpp | a fading voice takes the silent fast path | SURVIVED | killed test_audiotransport |
| T82 | freeze-ignores-voice-pause | AudioMixer.cpp | a paused voice goes on moving | killed test_audiotransport | - |
| T83 | freeze-dying-too | AudioMixer.cpp | a voice the cap took stays frozen under its fade and is never swept | killed test_audiotransport | - |
| T84 | delay-not-counted | AudioMixer.cpp | a scheduled start never arrives | killed test_audiotransport | - |
| T85 | delay-reads-frame | AudioMixer.cpp | a delayed voice is heard from its first frame | killed test_audiotransport | - |
| T86 | mixed-always | AudioMixer.cpp | a voice that has only waited counts as heard (its first parameters ramp) | killed test_audiotransport | - |
| T87 | loop-end-ignored | AudioMixer.cpp | a loop with an end before the clip's end plays past it | killed test_audiotransport | - |
| T88 | wrap-to-zero-based | AudioMixer.cpp | a loop wraps to the top of the clip and not to its start | killed test_audiotransport | - |
| T89 | wrap-silent | AudioMixer.cpp | a loop wrap says nothing | killed test_audiotransport | - |
| T91 | mix-fade-ignored | AudioMixer.cpp | a fade is not heard | killed test_audiotransport | - |
| T92 | mix-pause-gain-dropped | AudioMixer.cpp | pause is not heard (a click-free freeze but the sound goes on until the cursor stops) | killed test_audiotransport | - |
| T93 | mix-pause-gain-voice-only | AudioMixer.cpp | a group pause does not ramp | killed test_audiotransport | - |
| T94 | mix-pause-not-advanced | AudioMixer.cpp | a voice pause ramp never moves | killed test_audiotransport | - |
| T95 | mix-fade-off-by-one | AudioMixer.cpp | a fade lands a frame late | killed test_audiotransport | - |
| T96 | mix-fade-end-no-set | AudioMixer.cpp | a finished fade leaves the volume where it was | killed test_audiotransport | - |
| T97 | mix-fade-end-silent | AudioMixer.cpp | a finished fade says nothing | killed test_audiotransport | - |
| T98 | mix-fade-stop-no-finish | AudioMixer.cpp | a stopped voice is silent and never finishes | killed test_audiotransport | - |
| T99 | mix-grouppause-not-advanced | AudioMixer.cpp | a group pause ramp never moves | killed test_audiotransport | - |
| T100 | groups-start-paused | AudioMixer.cpp | every group starts paused | killed test_audiotransport | - |
| Z01 | path-limit-tight | ScriptEngine.cpp | a path of exactly 4096 bytes is refused | killed test_audiotransport | - |
| Z02 | path-empty-ok | ScriptEngine.cpp | an empty path is played | killed test_audiotransport | - |
| Z03 | group-default-master | ScriptEngine.cpp | a group that is none is Master | killed test_audiotransport | - |
| Z04 | group-negative | ScriptEngine.cpp | a negative group wraps into a real one | SURVIVED | killed test_audiotransport |
| Z05 | play-always-loops | ScriptEngine.cpp | every script play loops | killed test_audiotransport | - |
| Z06 | play-null-world | ScriptEngine.cpp | a block with no world dereferences it | killed test_audiotransport | - |
| Z07 | playat-null-position | ScriptEngine.cpp | a null position is read | killed test_audiotransport | - |
| Z08 | playat-nonfinite | ScriptEngine.cpp | a position at infinity is played | killed test_audiotransport | - |
| Z09 | playat-z-unchecked | ScriptEngine.cpp | a position whose z is not finite is played | SURVIVED | killed test_audiotransport |
| Z10 | stop-no-fade | ScriptEngine.cpp | a script's stop ignores its time | killed test_audiotransport | - |
| Z11 | pause-always | ScriptEngine.cpp | a script cannot resume | killed test_audiotransport | - |
| Z12 | isplaying-null-ledger | ScriptEngine.cpp | a read with no ledger dereferences it | killed test_audiotransport | - |
| Z13 | wasfinished-is-playing | ScriptEngine.cpp | wasFinished answers isPlaying | killed test_audiotransport,test_scripts | - |
| Z14 | groupvol-range-open | ScriptEngine.cpp | a group past the sixteen reaches the ledger (which refuses it too) | killed test_audiotransport | - |
| Z15 | setvolume-no-fade | ScriptEngine.cpp | a script's volume change ignores its time | killed test_audiotransport | - |
| Z16 | seek-zero | ScriptEngine.cpp | a script's seek always rewinds | killed test_audiotransport | - |
| Z17 | setpitch-one | ScriptEngine.cpp | a script's pitch change does nothing | killed test_audiotransport | - |
| Z18 | block-slots-swapped | ScriptEngine.cpp | isPlaying and wasFinished are swapped in the block | killed test_audiotransport,test_scripts | - |
| Z19 | context-no-audio | ScriptEngine.cpp | the context has no audio block | killed test_audiotransport,test_scripts | - |
| Z20 | block-no-world | ScriptEngine.cpp | the block has no world | killed test_audiotransport,test_scripts | - |
