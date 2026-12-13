# S11 review pass: mutants, the statement sweep and the lock-deletion loop (13 December 2026)

What the independent review of S11 found (23 findings against `0c09aac..6cd87a8`), what was done about each, and what was then asked of the fixes. The same method as [the pass before it](../2026-12-12-s11-mutants/README.md): every fix, and every test written for it, was broken on purpose one defect at a time in a scratch worktree, and the suites that could see it were run. A defect no suite fails is a finding: it got a case, or it is written below with its reason. The statements the pass added or changed were deleted one at a time (the sweep). The mixer's threading case, which the review said was not extended, was held to a harder standard than either: the lock of each of the thirty locked calls of `AudioMixer` was deleted in turn and the case run under ThreadSanitizer. The cloud that did this has no sound card and no Windows: what is held is what the mixer and the ledger COMPUTE, never what anyone hears, and never what MSVC or Media Foundation does.

**The pass found no defect in a FIX. It found places where a test of a fix could not tell the fix from its absence**, and gave each a case: the `-0.0` volume of a Play (R06), a detached engine's group holds (R19), the guard of a second give-back (a sweep row, `AudioLedger.cpp:112`), the length service's growth warning (its edge, its reset, and the three places that feed it: R36, R37, `AudioClipInfo.cpp:78` and `:113`), the comment count that wraps the damaged-Ogg list to eight bytes (R80: a segmentation fault without the cap), the ledger's term of the WHOLE hash, which nothing pinned (R98), and the mixer's threading case, which missed eight of the thirty locks it exists to hold (below). It also corrected two verdicts of the pass before it that were true only while no test pinned a hash the ledger is part of (the last section).

## What is here

| What | Where |
|---|---|
| The 75 named defects, one patch each (the patch is the defect, against the sources of its run) | [patches/](patches/) (`<id>-<name>.patch`) |
| The same list with what each breaks, the first run's verdict and the final run's, and the reason for each that stays | [mutants.tsv](mutants.tsv) (and the tables below) |
| The statement-deletion sweep, every statement with its verdict on the first pass and on the final one | [sweep-results.tsv](sweep-results.tsv) |
| The reasons, one line each, that the two TSVs are made from | [mutant-notes.tsv](mutant-notes.tsv), [sweep-notes.tsv](sweep-notes.tsv) |
| The tools | [tools/common.py](tools/common.py) (which suites are built and run for a mutant of which file, in stages), [tools/run_mutants.py](tools/run_mutants.py) (the named defects), [tools/sweep.py](tools/sweep.py) (the statements), [tools/collate.py](tools/collate.py) (the run folders into the two TSVs) |
| The ThreadSanitizer loop (its table is below; the logs are in the evidence folder `/home/user/w2-evidence/S11/review/`, which is not in the repository) | `tsan-lock-loop*.tsv` there |

```bash
git worktree add --detach /tmp/w1-mut-s11r <a commit that holds the tests under judgement>
cmake -S /tmp/w1-mut-s11r -B /tmp/w1-mut-s11r/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=OFF -DSUPERSONIC_BUILD_EDITOR=OFF     # OFF: see "Two trees" below
WT=/tmp/w1-mut-s11r OUT=/tmp/s11r-out python3 docs/planning/2026-12-13-s11-review-mutants/tools/run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
WT=/tmp/w1-mut-s11r BASE=6cd87a8 OUT=/tmp/s11r-sweep python3 docs/planning/2026-12-13-s11-review-mutants/tools/sweep.py list | run [files...]
python3 docs/planning/2026-12-13-s11-review-mutants/tools/collate.py mutants FIRST_RESULTS.jsonl FINAL_RESULTS.jsonl > mutants.tsv     # and: collate.py sweep FIRST_DIR FINAL_DIR > sweep-results.tsv
```

A mutant is KILLED by the first stage that fails (`tools/common.py` has the table), and `common.py` puts a mutated file back with `git checkout -- <file>`, so the scratch tree has to be at a commit (or an index) that already holds the tests under judgement. "Does not compile" is a build that failed and is not a verdict, except for R78 and R79, where the failure IS the verdict (below).

**Two trees.** The first runs were made in a tree built WITH `SUPERSONIC_WERROR`, and 14 of the 59 sweep statements and five named defects did not compile in it, because deleting the only use of a parameter or a variable is an error under it and says nothing about the tests. The tree was rebuilt without it for the second pass and the final runs. The named defects that were written to delete a statement were redefined with `(void)` forms (R15, R41, R65) so that they compile in either.

## The named defects (75)

The first run (73 of them, on the tests of the fixes as they were committed) killed 56, left 12 alive and could not compile 5 (R15, R41, R65 for the reason above, and R78 and R79, which are the build guard working). The cases the 12 asked for, and the redefinition of the three, were added, and **the final run of all 75 on the final sources and tests killed 67, left 6 alive and stopped 2 at the build, which is what a guard that stops the build is for**. R98 and R99 were added after the first run, with the whole-hash pin.

### Findings 21 and 22: no NaN and no negative zero in the ledger

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R01 | positive-zero-identity | a volume of -0.0 is a negative zero in the hash | killed test_audiotransport | killed test_audiotransport |
| R02 | seek-zero-frames-unguarded | an infinite seek on a clip with no length is inf times 0 | SURVIVED | SURVIVED |
| R03 | seek-negative-zero | a seek to -0.0 leaves a negative zero in the cursor | killed test_audiotransport | killed test_audiotransport |
| R04 | add-offset-unguarded | an infinite start offset on a clip with no length is inf times 0 | killed test_audiotransport | killed test_audiotransport |
| R05 | tick-uncapped | an infinite tick over an infinite delay is inf minus inf | killed test_audiotransport | killed test_audiotransport |
| R06 | play-volume-negative-zero | a Play at -0.0 keeps the sign | SURVIVED | killed test_audiotransport |
| R07 | set-volume-negative-zero | a SetVolume of -0.0 keeps the sign | killed test_audiotransport | killed test_audiotransport |
| R08 | group-volume-negative-zero | a group volume of -0.0 keeps the sign | killed test_audiotransport | killed test_audiotransport |

### Findings 4 and 6: a reset stops the voices at once and gives a group back to the game's gain

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R10 | reset-voices-left-orphans | a reset leaves the voices for an Update that the editor's Stop never runs | killed test_audiotransport | killed test_audiotransport |
| R11 | reset-engine-not-found | a reset does not find the attached engine | killed test_audiotransport | killed test_audiotransport |
| R12 | reset-group-not-given-back-at-once | a reset with an engine attached leaves the group to a later Update | killed test_audiotransport | killed test_audiotransport |
| R13 | reset-queued-restore-not-flagged | the queued restore sets the group to the command's zero instead of giving it back | killed test_audiotransport | killed test_audiotransport |
| R14 | hold-captures-every-time | the gain the game had is overwritten by the ledger's own the second time it sets the group | killed test_audiotransport | killed test_audiotransport |
| R15 | hold-applied-not-kept | the value the ledger applied is forgotten, so a later give-back cannot tell a slider from the ledger | does not compile | killed test_audiotransport |
| R16 | giveback-unconditional | a slider the player moved since is undone | killed test_audiotransport | killed test_audiotransport |
| R17 | giveback-to-one | a group is given back as 1 and not as what the game had | killed test_audiotransport | killed test_audiotransport |
| R18 | giveback-hold-kept | a group stays held after it was given back, so a second reset undoes the game's own later setting | killed test_audiotransport | killed test_audiotransport |
| R19 | detach-keeps-holds | a detached engine's holds are given back to the next engine | SURVIVED | killed test_audiotransport |
| R20 | giveback-out-of-range | a group past the table is indexed | SURVIVED | SURVIVED |
| R21 | hold-out-of-range | a group past the table is indexed | SURVIVED | killed test_audiotransport |
| R22 | drive-hold-skipped | the gain the game had is never noted | killed test_audiotransport | killed test_audiotransport |
| R23 | drive-flag-ignored | a reset's restore command sets the group instead of giving it back | killed test_audiotransport | killed test_audiotransport |

### Findings 3 and 7: what is bounded, cached or dropped says so once

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R30 | queue-full-silent | a full queue says nothing | killed test_audiotransport | killed test_audiotransport |
| R31 | queue-full-says-every-time | a full queue says it for every command | killed test_audiotransport | killed test_audiotransport |
| R32 | queue-warning-kept-across-reset | a second session's full queue is silent | killed test_audiotransport | killed test_audiotransport |
| R33 | failure-silent | a file that cannot be read for its length says nothing | killed test_audiotransport | killed test_audiotransport |
| R34 | growth-silent | a cache that grows without bound says nothing | killed test_audiotransport | killed test_audiotransport |
| R35 | growth-says-every-time | a cache that grows says it for every name past the limit | killed test_audiotransport | killed test_audiotransport |
| R36 | growth-flag-kept-by-clear | a cleared cache is silent about its next growth | SURVIVED | killed test_audiotransport |
| R37 | growth-limit-off-by-one | the warning comes one name early | SURVIVED | killed test_audiotransport |
| R38 | growth-after-remember-skipped | told names are not counted toward the warning | killed test_audiotransport | killed test_audiotransport |

### Findings 2, 1, 5 and 20: told and decoded lengths; the MP3 is measured by dr_mp3 everywhere

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R40 | told-flag-lost | what a game told is no more than a decode | killed test_audiotransport | killed test_audiotransport |
| R41 | decoded-overwrites-told | a decode replaces a length the game told | does not compile | killed test_audiotransport |
| R42 | forget-decoded-forgets-told | an unload forgets a length the game told (the defect) | killed test_audiotransport | killed test_audiotransport |
| R43 | forget-decoded-does-nothing | an unload leaves a stale decoded length | killed test_audiotransport | killed test_audiotransport |
| R44 | decoded-marked-told | what an engine decoded is kept like a told one, so an unload leaves it | killed test_audiotransport | killed test_audiotransport |
| R45 | addclip-told-as-decoded | a clip a game made is forgotten by an unload | killed test_audiotransport | killed test_audiotransport |
| R46 | addclip-replace-told-as-decoded | a clip a game replaced is forgotten by an unload | killed test_audiotransport | killed test_audiotransport |
| R47 | loadclip-told | a file's decoded length is kept after an unload | killed test_audiotransport | killed test_audiotransport |
| R48 | unload-forgets-everything | an unload forgets what a game told (the defect) | killed test_audiotransport | killed test_audiotransport |
| R49 | unload-forgets-nothing | an unload leaves the length of a file that is gone | killed test_audiotransport | killed test_audiotransport |
| R50 | reload-forgets-everything | a reload forgets what a game told (the defect) | killed test_audiotransport | killed test_audiotransport |
| R51 | reload-forgets-nothing | a reload leaves the length of the file that changed | killed test_audiotransport | killed test_audiotransport |
| R60 | length-service-uses-load | the length service decodes an MP3 with what plays it (equivalent off Windows) | SURVIVED | SURVIVED |
| R61 | for-length-always-load | LoadForLength is Load (equivalent off Windows) | SURVIVED | SURVIVED |
| R62 | for-length-always-portable-mp3 | every file is read as an MP3 | killed test_audiotransport | killed test_audiotransport |
| R63 | matches-never | a decode is never what the ledger would measure, off Windows | killed test_audiotransport | killed test_audiotransport |
| R64 | portable-read-skipped | a file that cannot be read is decoded as nothing | killed test_audiotransport | killed test_audiotransport |
| R65 | loadmp3-not-portable | LoadMp3 off Windows refuses everything | does not compile | killed test_audio,test_audiotransport |

### Findings 9, 10 and 17: the fold, its guard and its pins

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R70 | fold-entry-count-deleted | the number of entries is not folded (the closing sweep's row 246, called equivalent while no ledger hash was pinned) | killed test_audiotransport | killed test_audiotransport |
| R71 | fold-counter-deleted | the handle counter is not folded | killed test_audiotransport | killed test_audiotransport |
| R72 | fold-order-dependent | the order the entries were made in is state | killed test_audiotransport | killed test_audiotransport |
| R73 | fold-seed-changed | an entry's fold starts from another number | killed test_audiotransport | killed test_audiotransport |
| R74 | fold-fields-swapped | two fields of an entry are folded in the other order | killed test_audiotransport | killed test_audiotransport |
| R75 | fold-group-fade-deleted | a group's fade is not folded | killed test_audiotransport | killed test_audiotransport |
| R76 | fold-group-target-deleted | a group's target is not folded | killed test_audiotransport | killed test_audiotransport |
| R77 | fold-total-deleted | no entry is folded | killed test_audiotransport | killed test_audiotransport |
| R78 | fold-extra-field | a field is added to Entry and not folded: the build must stop (the static_assert) | does not compile | does not compile |
| R79 | static-assert-number-changed | the guard's number is wrong: the build must stop | does not compile | does not compile |
| R98 | whole-hash-ledger-domain-dropped | the ledger's term of StateHash::Compute is not domain-separated (the old H02, called unobservable while nothing pinned the whole hash) | - | killed test_audiotransport |
| R99 | whole-hash-ledger-always-folded | a ledger nobody has used is in the hash: every pinned hash of a game that never plays through it moves | - | killed test_audiotransport |

### Finding 23: a damaged Ogg comment header

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R80 | vorbis-count-cap-removed | a count between 2^20 and 2^28 allocates up to two gigabytes (the outcome is the same refusal: a bound on memory) | SURVIVED | killed test_audio |
| R81 | vorbis-null-init-removed | the entries behind a comment that cannot be allocated are wild | killed test_audio | killed test_audio |
| R82 | vorbis-count-not-kept | the list is allocated and its count never set: the comments are not read | killed test_audio | killed test_audio |
| R83 | vorbis-count-not-zeroed | a count that could not be allocated stays above a null list (the defect) | killed test_audio | killed test_audio |
| R84 | vorbis-vendor-guard-removed | a vendor string of a negative length (a refusal by the allocator anyway, off a caller's buffer) | SURVIVED | SURVIVED |
| R85 | vorbis-comment-guard-removed | a comment of a negative length (a refusal by the allocator anyway) | SURVIVED | SURVIVED |
| R86 | vorbis-guard-too-tight | a file with three comments is refused | killed test_audio | killed test_audio |

### Findings 19 and 8: the folder tool's self-test, and the mixer's threading case

| Id | Name | What it breaks | First run | Final run |
|---|---|---|---|---|
| R90 | tool-folder-message-to-stdout | the refusal of a missing folder is printed into the run again | killed test_audio | killed test_audio |
| R91 | tool-file-failure-to-stdout | the line for a file that does not decode is printed into the run again | killed test_audio | killed test_audio |
| R92 | tool-summary-to-stdout | the summary line is printed into the run again | killed test_audio | killed test_audio |
| R93 | tool-empty-folder-silent | an empty folder fails and says nothing | killed test_audio | killed test_audio |
| R95 | hammer-never-seeks | the case no longer makes a call it lists | killed test_mixer | killed test_mixer |
| R96 | hammer-never-fades | the case no longer makes a call it lists | killed test_mixer | killed test_mixer |
| R97 | hammer-never-pauses-groups | the case no longer makes a call it lists | killed test_mixer | killed test_mixer |

### The 8 that stay, each with its reason

| Id | Name | Why it stays |
|---|---|---|
| R02 | seek-zero-frames-unguarded | EQUIVALENT: a seek of a clip with no frames is `wanted > 0.0 ? min(wanted, frames) : 0.0` in the code, and a NaN (infinity times a rate of 0) fails `wanted > 0.0`, so the clip is at 0 without the frames == 0 branch too; the branch is there so that no product is formed for a clip with no length (read: it says so), and takes no part in the answer. |
| R20 | giveback-out-of-range | UNOBSERVABLE without an address sanitizer: GiveBackGroup of a group past the table reads the bytes after the ledger's own table and returns at `!held`, or writes nothing; no caller passes one (SetGroupVolume refuses a group past the table before anything is queued). The case calls it with 200 and with the table's size so that the orchestrator's ASan run has a call to look at, and R21, the same guard in HoldGroup, which WRITES past the table, is killed (a crash or a corrupted neighbour). |
| R60 | length-service-uses-load | EQUIVALENT on every platform that is not Windows (this one): there `AudioClip::Load` of an MP3 IS the portable decode (LoadMp3 is LoadMp3Portable), so the length service reading with Load or with LoadForLength is one answer. What the mutant breaks is the Windows half, which only a Windows run can tell: step 3 of the local handoff (the ledger measures the MP3 fixture at 13230 frames where Media Foundation gives 15600). |
| R61 | for-length-always-load | EQUIVALENT off Windows, as R60 (LoadForLength is Load for everything but an MP3, and for an MP3 off Windows they are one decode); the Windows half is step 3 of the local handoff. |
| R78 | fold-extra-field | KILLED BY THE BUILD, which is the guard's job: the compile stops with "static assertion failed: AudioLedger::Entry changed: fold the new field in AudioLedger::FoldInto, add it to the two every-field tests in tests/test_audiotransport.cpp, and only then change this number" (evidence/S11/review/r78-compile.txt). The judge reports it as "does not compile" because it reads a failed build as no verdict. |
| R79 | static-assert-number-changed | KILLED BY THE BUILD: the same static_assert, the number changed to 152 (r79-compile.txt). |
| R84 | vorbis-vendor-guard-removed | EQUIVALENT in outcome for the engine's allocator (malloc): a vendor length below zero or past 0x7ffffff0 makes `setup_malloc` ask for a size that rounds to 0 (and answers NULL) or that wraps negative (malloc of a huge size_t, NULL), or a transient allocation of up to 2 GB whose read then runs out of packet: a refusal every way, with and without the guard. The guard is for a caller that gives the decoder its own buffer (stb_vorbis's alloc_buffer), where a negative size moved the allocator's offset backwards and the terminator was written before the buffer: the engine passes none. The patch stays, it is the cheap half of the fix. |
| R85 | vorbis-comment-guard-removed | EQUIVALENT in outcome, as R84, for a comment's length. |

Of the 8, **R78 and R79 are kills** (`static assertion failed: AudioLedger::Entry changed: fold the new field in AudioLedger::FoldInto, add it to the two every-field tests in tests/test_audiotransport.cpp, and only then change this number`), and **R20** is a guard whose absence only an address sanitizer can see: the case calls it with a group past the table so that the orchestrator's ASan run has a call to look at (R21, the same guard on the call that writes, is killed). R02, R60, R61, R84 and R85 are equivalent in the sense the table says, R60 and R61 on this platform only: the Windows half of the MP3 length is a local step (S11.16 of the handoff) that no cloud run can take.

**What the pass could not test**: anything inside `#if defined(_WIN32)` (`readWholeFile`'s UTF-8 open, `LoadMatchesLoadForLength`'s MP3 branch, `LoadMp3`'s Media Foundation path) is not compiled in this tree, so a deletion there changes nothing; and the vendored Ogg guards are for a caller that passes its own allocation buffer, which the engine does not. Both are written in the tables, not hidden in a count.

## The statement-deletion sweep (59 statements)

The statements the pass added or changed (a diff against `6cd87a8`) in `AudioLedger.cpp` (21), `AudioClipInfo.cpp` (13), `AudioClip.cpp` (10), `AudioEngine.cpp` (5), `AudioSystem.cpp` (4) and `stb_vorbis.c` (6), deleted one at a time. **First pass: 29 killed, 16 alive, 14 did not compile** (the WERROR tree, above). **Final pass on the final tests, in the tree without WERROR: 46 killed, 11 alive, 2 do not compile.** The survivors of the first pass that asked for a case got one (`AudioLedger.cpp:112`, `AudioClipInfo.cpp:78` and `:113`, and the 14 that did not compile were judged in the second tree: 11 killed, one that is a `(void)` and nothing, and 2 that are not statements of their own).

| Statement | First pass | Final pass | Why it stays |
|---|---|---|---|
| `AudioClip.cpp:72` `MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wide);` | SURVIVED | SURVIVED | WINDOWS ONLY: inside `#if defined(_WIN32)` (readWholeFile's UTF-8 path), so this tree does not compile it and a deletion changes nothing here. Written, not compiled, anywhere: step 3 of the local handoff compiles it. |
| `AudioClip.cpp:73` `wpath.resize(static_cast<std::size_t>(wide - 1));` | SURVIVED | SURVIVED | WINDOWS ONLY, as above. |
| `AudioClip.cpp:74` `file.open(std::filesystem::path(wpath), std::ios::binary \| std::ios::ate);` | SURVIVED | SURVIVED | WINDOWS ONLY, as above. |
| `AudioClip.cpp:76` `file.open(path, std::ios::binary \| std::ios::ate);` | SURVIVED | SURVIVED | WINDOWS ONLY, as above (the ANSI-code-page fallback of the same function). |
| `AudioClip.cpp:439` `if (extensionOf(path) == ) return LoadMp3Portable(path, out, error);` | SURVIVED | SURVIVED | EQUIVALENT off Windows: for an MP3, `LoadForLength` is LoadMp3Portable, and `Load` of an MP3 off Windows is LoadMp3Portable too. R61, the same line as a named mutant; the Windows half is step 3 of the local handoff. |
| `AudioClip.cpp:445` `return extensionOf(path) != ;` | SURVIVED | SURVIVED | WINDOWS ONLY: the Windows branch of LoadMatchesLoadForLength; off Windows it is `return true`. Step 3 of the local handoff. |
| `AudioClip.cpp:447` `(void)path;` | does not compile | SURVIVED | NOT A BEHAVIOUR: `(void)path;` silences the unused parameter of the branch that is not Windows. |
| `AudioEngine.cpp:1243` `if (AudioClip::LoadMatchesLoadForLength(path)) rememberLength(path, it->second, ` | does not compile | does not compile | NOT A STATEMENT OF ITS OWN: it is the `if` of an if/else (`if (matches) rememberLength(...); else ForgetDecoded(...)`): without it the `else` has no `if`. The deletion that means something here is R47 (the told flag), killed; the `else` branch runs only on Windows, for an MP3, where the condition is false (step 3 of the local handoff). |
| `AudioLedger.cpp:69` `if (engine) engine->Stop(voice.voice);` | does not compile | does not compile | NOT A STATEMENT OF ITS OWN: it is the `if` of an if/else (`if (engine) engine->Stop(...); else orphans.push_back(...)`), and without it the `else` has no `if`: it does not compile in either tree. The deletion that means something is R10 (every voice left to the next Update), killed. |
| `AudioLedger.cpp:110` `if (group >= AudioGroups::kSlots) return;` | SURVIVED | SURVIVED | UNOBSERVABLE without an address sanitizer: the same guard as R20 (GiveBackGroup, a group past the table; no caller passes one). R21, the guard of HoldGroup, which writes, is killed. |
| `AudioLedger.cpp:343` `entry->elapsed = 0.0;` | SURVIVED | SURVIVED | EQUIVALENT: an entry with no frames is at 0 from its Play and finishes in its first tick, so its cursor is already 0 when Seek sets it to 0; the same reasoning as R02. |
| `stb_vorbis.c:3655` `if (len < 0 \|\| len > 0x7ffffff0)                 return error(f, VORBIS_invali` | SURVIVED | SURVIVED | EQUIVALENT in outcome for the engine's allocator, see R84. |
| `stb_vorbis.c:3682` `if (len < 0 \|\| len > 0x7ffffff0)              return error(f, VORBIS_invalid_s` | SURVIVED | SURVIVED | EQUIVALENT in outcome for the engine's allocator, see R85. |

Every other row is in [sweep-results.tsv](sweep-results.tsv) with the suite that killed it.

## The lock-deletion loop: ThreadSanitizer over every locked call of `AudioMixer` (finding 8)

The review said the mixer's threading case (`testMixerSurvivesConcurrentParameterChanges`) did not make the new transport calls. The first extension made them all, one operation per locked call, with a count that fails the case if one is never made, and showed it with ONE deletion (`SeekSeconds`) under ThreadSanitizer: the old case passed, the new one reported the race. That proved the calls are made. It did not prove the case would notice the lock missing from each. **So the `lock_guard` of each of the thirty locked calls of `src/core/AudioMixer.cpp` was deleted in turn, the case built under `-fsanitize=thread` (RelWithDebInfo, `build-check/tsan`) and run with `TSAN_OPTIONS=halt_on_error=1`; a deletion is SEEN when the run reports `ThreadSanitizer: data race` (exit 66).** The mixer was put back each time (a trap) and the loop ends with a run of the unmodified mixer. The loop is [tools/tsan_lock_loop.sh](tools/tsan_lock_loop.sh); a deletion that is not seen is run again, up to three times, because a race is two threads meeting.

| Version of the case | Seen of 30 | Not seen |
|---|---|---|
| One operation per locked call, one game thread (the first extension, commit 45fa526) | 22 | MaxVoices, TakeStolen, IsPlaying, PositionOf, GroupGain, IsPaused, SetGroupPaused, IsGroupPaused |
| One extra thread that only asks | 23 | IsReadingClip, DropFadingVoicesReading, GroupGain, Pause, Resume, DurationSecondsOf, IsGroupPaused |
| Two game threads, the operations still in pairs | 29 | GroupGain |
| **Two game threads, one call to an operation, StopWithFade every time it is picked (the case as committed, f5e7ecd)** | **30** (29 on the first run of the test, GroupGain on the second) | - |

Why a question was not seen: the mutex also guards the questions (`IsPlaying`, `PositionOf`, `IsPaused`, `IsGroupPaused`, `GroupGain`, `MaxVoices`, `TakeStolen`), and a question asked by the one thread that makes every change is ordered after every write that thread's last locked call saw. It races only in the nanoseconds between a write by another thread and its own read, which is why a pair of calls (a locked one, then the unlocked one) hid the second even from two game threads. The case now runs two game threads over the whole list, each held to making every call (and running on past its 200 ms, to ten seconds at most, until it has: a loaded machine and a thread that started late made one run in nine fail on a count), one call per operation.

| Line | Call | Final loop | Run of the test it was seen in | Reported at |
|---|---|---|---|---|
| 197 | Add | SEEN | attempt=1 | AudioMixer.cpp:241 |
| 342 | SetMaxVoices | SEEN | attempt=1 | AudioMixer.cpp:323 |
| 349 | MaxVoices | SEEN | attempt=1 | AudioMixer.cpp:343 |
| 354 | Stats | SEEN | attempt=1 | AudioMixer.cpp:356 |
| 374 | TakeStolen | SEEN | attempt=1 | AudioMixer.cpp:376 |
| 381 | IsReadingClip | SEEN | attempt=1 | AudioMixer.cpp:404 |
| 391 | DropFadingVoicesReading | SEEN | attempt=1 | AudioMixer.cpp:393 |
| 401 | Remove | SEEN | attempt=1 | AudioMixer.cpp:404 |
| 410 | SetParameters | SEEN | attempt=1 | AudioMixer.cpp:745 |
| 443 | SetVoiceMode | SEEN | attempt=1 | AudioMixer.cpp:248 |
| 463 | IsPlaying | SEEN | attempt=1 | AudioMixer.cpp:312 |
| 469 | PositionOf | SEEN | attempt=1 | AudioMixer.cpp:404 |
| 475 | VoiceCount | SEEN | attempt=1 | AudioMixer.cpp:241 |
| 485 | SetGroupGain | SEEN | attempt=1 | AudioMixer.cpp:247 |
| 495 | GroupGain | SEEN | attempt=2 | AudioMixer.cpp:488 |
| 524 | TakeEvents | SEEN | attempt=1 | AudioMixer.cpp:503 |
| 532 | Pause | SEEN | attempt=1 | AudioMixer.cpp:742 |
| 541 | Resume | SEEN | attempt=1 | AudioMixer.cpp:544 |
| 548 | IsPaused | SEEN | attempt=1 | AudioMixer.cpp:241 |
| 554 | SeekSeconds | SEEN | attempt=1 | AudioMixer.cpp:254 |
| 576 | SetLoop | SEEN | attempt=1 | AudioMixer.cpp:404 |
| 587 | SetLoopPointsSeconds | SEEN | attempt=1 | AudioMixer.cpp:768 |
| 607 | FadeTo | SEEN | attempt=1 | AudioMixer.cpp:821 |
| 635 | StopWithFade | SEEN | attempt=1 | AudioMixer.cpp:250 |
| 659 | PositionSecondsOf | SEEN | attempt=1 | AudioMixer.cpp:241 |
| 668 | DurationSecondsOf | SEEN | attempt=1 | AudioMixer.cpp:241 |
| 678 | SetGroupPaused | SEEN | attempt=1 | AudioMixer.cpp:860 |
| 688 | IsGroupPaused | SEEN | attempt=1 | AudioMixer.cpp:683 |
| 699 | SetGroupGain | SEEN | attempt=1 | AudioMixer.cpp:630 |
| 846 | Mix | SEEN | attempt=1 | AudioMixer.cpp:241 |

The unmodified mixer is clean under ThreadSanitizer (four runs of the final case, `f8d-green-tsan-1..4.txt`) and under Release (many runs). `tools/check.sh tsan` needs no change: no other suite starts a thread.

## Correction to the pass before it (finding 17)

The sweep of 12 December called the row `AudioLedger.cpp:399` (`out.U64(m_entries.size())`) EQUIVALENT ("a different count with the same sum is a collision of the hash") and its named defect H02 (`fold-no-domain`) UNOBSERVABLE ("a value pinned to say so would be a recorded golden"). Both were true only because nothing pinned a hash the ledger is part of. The review pass pinned the ledger's own fold at ten places of a fixed script (`testTheLedgersFoldOfAFixedScriptIsPinnedAtTenPlaces`: a NEW pin, GCC 13.3 and Clang 18.1.3 agreeing) and `StateHash::Compute` of a registry with only the ledger at four of them. **R70, the entry count deleted, and R98, the ledger's domain dropped from `Compute`, are killed**, so those two are defects the tests can see: of the previous pass's 16 named defects that stayed, 15 stay (13 equivalent, one unreachable, one held by a step that is not a suite's; it read 13, 1, 1 and 1), and of its 41 statements, 40 (34 equivalent, 4 unreachable, 2 unobservable; it read 35, 4 and 2). The previous README carries a note.
