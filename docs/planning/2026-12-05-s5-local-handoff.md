# Local verification handoff: entity lifecycle (S5), 5 December 2026

> **At the merged line (6 December 2026, `wave1/int3`) three numbers in this document moved, and the rest of it is as its lane wrote it.** The script ABI minors are S1 14.5, S5 14.6 and S3 with X1 together 14.7 (this document calls its own slots 14.5 and a physics block of five or six pointers: at the merged line the block is TEN pointers, S1's four at 3 to 6, then `raycastAll` 7, `overlap` 8 and `shapeCast` 9; the world block is 17 pointers); the repository has 82 registered suites and 84 `ctest` entries (this document counts its lane's 78 or 79 and 80 or 81); and `physics_bench` prints six lines, `stacks`, `queries`, `chains` and `triggers` held by `tools/check.sh bench` and `exact` and `casts` printed and pinned nowhere, with `queries` equal to `cbcced82187a528c` on GCC and on Clang (S1's review pass made the bench draw into locals, so the Clang value this document quotes no longer exists). Where a step below says 14.5, six pointers or offset 3, 4 or 5 for these slots, read 14.7, ten and 7, 8 or 9.

**Read this first if you are the agent asked to verify S5 on the owner's PC and laptops.**
It says what S5 changed, what the cloud session has and has not checked, and what to run, in order, with the
result each step should give written down *before* the run. It is the thirteenth document of this kind, and it
sits on top of the twelve before it, **none of which has been run yet** (every Outcome section below is empty):

| Still owed from Wave 0 | File |
|---|---|
| E0, the engine lines joined | [2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) |
| F3, the shader build path (the owner's PC) | [2026-11-28-f3-local-handoff.md](2026-11-28-f3-local-handoff.md) |
| F8 and F13, the GPU-pass harness and the fixture pictures | [2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md), [2026-11-28-f13-local-handoff.md](2026-11-28-f13-local-handoff.md) |
| S4, the plugin ABI | [2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md) |
| S6, identity and signals | [2026-11-28-s6-local-handoff.md](2026-11-28-s6-local-handoff.md) |
| S7, time control | [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) |
| S8, the random service | [2026-11-28-s8-local-handoff.md](2026-11-28-s8-local-handoff.md) |
| S9, window and present mode | [2026-11-28-s9-local-handoff.md](2026-11-28-s9-local-handoff.md) |
| S22a, the physics debug view | [2026-11-28-s22a-local-handoff.md](2026-11-28-s22a-local-handoff.md) |
| S28, performance guardrails | [2026-11-28-s28-local-handoff.md](2026-11-28-s28-local-handoff.md) |
| HU17, the tick and the headless run | [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) |

S5 is built on all of them (the prefab and scene formats on X2's per-kind versions, the ABI on S4's minors, the hash on S8's and S7's
terms, the picture check on F8's and F13's conventions), so **run those first, in the order their own files say, and treat a failure
there as the thing to fix before this one**: a moved value in S5 is only a finding if the Wave 0 values it is compared with are the
ones those files record. Their rules (the E0 handoff's six) and recipes apply here unchanged and are not repeated: a failing check
is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable
once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK
versions; report on a branch, not `main`.

The work is [card S5](2026-11-27-plan/cards/S5.md) of the [detailed plan](2026-11-27-detailed-plan.md): an entity SUBTREE as a first-class
thing (a prefab that is a tree, a destroy and a duplicate that take the subtree), a flag that switches an entity and everything under it
off for every system, the script ABI's three new slots and the one meaning change that came with them, and the measurement that decided not
to build a pool. It sits on branch `wave1/c`, after Wave 0 and HU17 (`c877307`). **The code to verify** is the tip of that branch at
which this file exists. Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other
records in this directory this is a dated snapshot: append your results to the Outcome at the foot, on a branch
(`local-verification-s5`), and do not edit the sections above it.

## What S5 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has six entries (headings beginning "Subtrees and tree prefabs (S5, steps 1 to 3)", "Switching entities
off (S5, steps 5 and 6)", "Every system honours the flag (S5, step 7)", "Script ABI 14.5", "The editor and subtrees (S5, step 4)" and
"spawn_bench, and the decision not to build a PrefabPool"). In short:

- **A prefab may be a tree.** An entity with children saves `{ "Version": 3, "Entities": [...] }` with `Parent` and `JointConnectedBody`
  as indices; an entity with none saves the flat file it always did, byte for byte. A malformed tree is refused before anything is
  created. A root that hangs from a parent is saved where it stands (its world placement), where it used to be saved at its
  parent-relative transform and come back somewhere else. No committed scene or prefab changes: there are no `.prefab` files in the tree.
- **`Activation::SetActive` / `IsActive`** (and `InactiveComponent`, `"Active": false`): switched off, an entity and everything under it is
  absent to physics (contacts end, a joint to it is ignored), scripts, flipbooks, particles, animation, lights, drawing and shadows, the UI,
  navigation, audio (the voice stops), and is never the camera, the sun or the listener. Saved, undone, hashed only while set.
  `InterpolationSystem` keeps running for it on purpose (the determinism argument is in ARCHITECTURE.md 3d).
- **A hidden or switched-off quad no longer holds a texture-coordinate slot** (`GatherUvTransforms`), and an inactive skin no longer holds
  palette capacity: the one change a scene that switches nothing off can see, and it moves no picture unless the 4095 slots were exhausted.
- **Script ABI 14.5**: `spawnPrefabEx` (the token the spawned root will have), `setActive` (queued, switch-ons before switch-offs),
  `isActive`; and `destroyEntity` now takes the subtree (a meaning change taken as a minor: **an owner decision, below**).
- **The editor**: Delete takes the subtree, *Delete (keep children)*, Ctrl+D copies the subtree, Save as Prefab writes it, an *Active*
  checkbox, dimmed rows, "Entities: N (M inactive)".
- **No `PrefabPool`**: `spawn_bench` measured reuse at 1.21x, the gate is 2x.

**The review fix pass** (a second set of commits on the same branch, 5 December 2026, after four independent reviewers read the card; the UPGRADING entry "S5 review fix pass" and the card's "As built (running)" say what and why):
`SetActive(true)` on an entity that was already on cleared its drawing history and made the next tick read the frame-rate-dependent drawn value (now it changes nothing), a subtree is collected to
its tip however deep (a chain of 5000 was destroyed to 4097), `SavePrefab` and `CloneSubtree` refuse what `InstantiatePrefab` would refuse (more than 16384 entities, a Parent ring), a prefab
whose `Entities` key is not an array is refused, the UI layout of a scene that switches nothing off is as it was, and `SupersonicHeadless` does not refuse an unregistered script on a switched-off
entity. The tree picture check gained a sun and a HUD. Docs now say that one script's own off-then-on ends OFF, and that bodies switched off make contact Exits arrive in an unordered container's
order unless `sortedContactExits` is set. None of it moves a hash, a replay or a picture of a scene that switches nothing off.

**Values that moved on purpose: none in any engine hash, replay, golden or benchmark checksum.** `MainScene` records `4b4f6070b2b09b25
d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, with the eleven pins of `tools/check.sh replay`;
`test_determinism`'s `kCanonical` 9336017844395371136; `physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`. What moved is
assertions that name a version or a count: `test_serialize`'s "a Version 3 prefab is the future's" is now "a Version 4 prefab is"; `test_scripts`'
minor (4 to 5) and world block (13 to 16 pointers); `test_scriptabi`'s 14.5 row; and one assertion of the step-0 characterization case
(a destroyed parent's child used to survive as a root).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318 or what `vulkaninfo` says) under Xvfb unless a line
says otherwise. **There is no MSVC, no real GPU, no display, no second CPU, no audio device and no game repository in the cloud.**

What ran, at the tip of `wave1/c` (the commit this file is in), and what each result says. Every log is in `/home/user/w1-evidence/S5/` on the cloud box (outside git; the
numbers are copied here). **Nothing below was run on MSVC, a real GPU, a second CPU, with an audio device, with the Vulkan validation layers (the package was not installed on this box), with the editor
driven by a person, or against either game.**

| Leg | Result | What it does not say |
|---|---|---|
| Release build of every target, `SUPERSONIC_WERROR=ON`, GCC 13.3 | no warning; a second `ninja` finds nothing to do; `GameScripts` builds against 14.5 | MSVC, whose `/W4` and `/we4244 /we4267` are the owner's (L1) |
| `ctest`, the whole tree, run serially (`-j1`) | **81 of 81 pass** (79 suites, `test_shaderlock`, `test_reporttext`). Skipped by their own lines: `test_activation` (no audio voice can start here; the leg says so and is NOT CHECKED), `test_hotreload` (root), and `test_device` / `test_gpupass` when ctest is run outside `xvfb-run` (they pass under `tools/check.sh device`, below) | `test_activation`'s audio leg; `test_hotreload` as a user who cannot write into the plugin folder. Under `-j2` on this loaded box `test_scriptabi`'s one wall-clock case (S4's: the cost of `getWorldPosition` grows with depth, bound 9.0) failed once at 9.14 and once at 9.45 on Clang; alone it passes (566, then 574 checks, 0 failures) |
| `tools/check.sh replay` (`SUPERSONIC_REQUIRE_DISPLAY=1`, lavapipe under Xvfb), all **eleven pins** | exit 0: MainScene `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, TimeStutter, RandomWalk and SignalDemo as recorded by the unmodified app, K9 to K12 of the corpus, the stall and the hold and the seed probes; every corrupted-checkpoint control caught at its tick | another compiler's or CPU's checkpoints: that is L2 |
| The simulation corpus, `tools/verify-sim-corpus.sh compare --base /home/user/hu17-base/corpus-base` | **identical**: 29 lines, 128 files, the unmodified app's traces; the two runs of this build agree byte for byte | the headless half's comparison across the modes (`tools/check.sh corpus`): not run, S5 does not touch the tick |
| `physics_bench` | `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`, the unmodified tree's checksums (milliseconds on a loaded box mean nothing and are not quoted) | MSVC's own three, which L3 compares between the two builds |
| `tools/fixtures.py diff --base <engine built at c877307> --new <this engine>` | **11 of 11 identical** (AllPasses, MainScene and the nine fixture scenes) | `check` against a recorded baseline: **NOT CHECKED** here (`tests/fixtures/baseline/` holds no file for this Mesa's GPU, as for every cloud session), so L4's second command is the laptops' |
| `tools/verify-activation.sh` (in `tools/check.sh frames`) | the switched-off scene writes the deleted scene's PNG byte for byte (37218 bytes) twice, and the control with the subtree ON writes another (38562); `--selftest` held. Against the UNMODIFIED engine (`c877307`) it FAILS at step 1 (38562 bytes, the active scene's): the control that says the check can fail | a real GPU, and the validation layers |
| `tools/check.sh frames`, `device`, `docs`, `options`, and `headless` but for one flake | `frames`, `device`, `docs`, `options` pass (`frames` includes the two startup paths and `verify-failed-start`; `device` runs `test_device` and `test_gpupass` twice, the second time with the capture labels asked for; `docs` agrees on the 79 suites, the badge and every named path; `options` includes the game's-eye subproject leg). **`headless` passes every leg (the four pins and K9 to K12 through `SupersonicHeadless`, both corrupted-checkpoint controls, the two-process leg, the exit table) and its link check passed in the first full run and in 2 of 6 direct runs, and FAILED in the others, by a race in HU17's tool and not by anything S5 changed**: `verify-headless-link.sh` feeds a 1.2 MB `nm` listing through `printf | grep -q` under `pipefail`, `grep -q` leaves at its first match and `printf` dies of SIGPIPE, and the pipeline reads as a failure about once in four on the new binary and 2 of 40 on the binary built at `c877307` (`/home/user/w1-evidence/S5/final/link-check-pipe-race-repro.sh`). A one-line fix is `grep -E ... > /dev/null` for `grep -qE`; it is HU17's tool, so it is not touched here, and L1 says what to do when it flakes | `validation` (below), `fixtures` (above) |
| `tools/check.sh validation` | **NOT RUN**: `VK_LAYER_KHRONOS_validation` is not installed on this box, so the step would build its tree and then fail, by design, saying the layers did not load | L9 |
| `tools/check.sh speed` | exit 0: `speed selftest: 117 checks, 0 failed`, and the `[Counts]` and `[Sim]` blocks of the four scenes equal `tools/speed/counts.json` exactly (milliseconds are not compared: no machine id was given, and none would mean anything on this box) | the laptops' baselines: milliseconds only warn |
| Clang 18.1.3 (`-DSUPERSONIC_WERROR=ON`, Release, its own tree, benchmarks on) | every target builds with no warning; all 81 ctest entries pass except one run of `test_scriptabi`'s wall-clock case under load (9.45 against 9.0), which passes 3 of 3 alone from the repository root (574 checks) | libc++, arm64, macOS |
| `spawn_bench` | reuse 1.21x (196.9 ms against 163.3 ms for 10,000 four-entity spawns; 51 against 65 allocations each): the PrefabPool gate is 2x, so none was built | a real allocator on a laptop (L7) |
| The mutation pass (`docs/planning/2026-12-05-s5-mutants/`) | 107 deliberate defects, one at a time: **104 caught**, 1 equivalent (P10), 1 cost only (R04) and 1 held a level below the picture (R08); the first pass left seven unheld and each got a case (README of that folder) | |
| The statement-deletion sweep over the functions the card created | 246 statements of the functions this card created: 83 are declarations that cannot be deleted, **122 killed, 41 survived**; the cases it asked for killed 18 of those, and the 23 left are each classified in that README (equivalent by reading the code, cost only, a log line, or an old line that sat beside the card's) | |

Two things worth knowing before you start. **The first `ctest` of a fresh tree on this box is not a measurement of S5's tick cost**: the box is shared and its load average ran at 12 to 16 for the whole session, which is why no millisecond is
quoted anywhere above. And **`test_activation` ends Skipped here** and is registered to say so (`SKIP_RETURN_CODE 77`, as `test_simdriver` is): the only leg it could not run is the one that needs a real audio voice, and
the decision that leg watches (`AudioSystem::ShouldSound`) is held without a device in the same suite.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 81 entries; `test_activation` and `test_hotreload` **Skipped only where their own line says so** | `test_activation` is Skipped where no audio voice can start; on a machine with an audio device it must RUN that leg and not skip |
| `test_serialize` on MSVC | the three literals (scene text with and without ids, a flat prefab) pass | captured from the unmodified GCC writer; every number in them is written with `%g` precision that MSVC prints the same way. A difference is a finding about the number formatting, never a value to re-capture |
| `MainScene` and the ten other pins of `tools/check.sh replay` | unchanged | S5 moves no hash |
| `physics_bench`, built at `c877307` and at this tip on the same machine and compiler | the same three checksums at both (they are not GCC's on MSVC: compare the two builds with each other; on Clang the `queries` row is `8e644dd8cb1f3060` at both, not GCC's `cbcced82187a528c`, which predates S5) | an inactive entity costs one branch per system and no skip changes an order |
| `tools/verify-activation.sh` on a real GPU | three triples (subtree, sun, HUD), each: inactive and deleted identical; repeatable; the control differs; the last line says `a switched-off subtree, sun and HUD draw exactly what the scene without them draws; switched on, they do not.` | both runs share one device; the HUD is compared through `--screenshot-ui`. The byte counts printed on the cloud box (37218 / 38562, 18643 / 18116, 19728 / 21621) are lavapipe's and mean nothing elsewhere |
| `test_prefabtree`, `test_speed`, `test_activation`, `test_simdriver` on MSVC Release, after the fix pass | no failure; `test_speed` PRINTS no "nothing-to-do allocations not counted" line in Release (the counter counts there) and holds exact zeros | the exact zeros are the claim: `CollectSubtrees` of no roots and `SetActive(true)` of an entity that is on allocate nothing; a count above zero on MSVC is a finding about its containers, not a number to loosen |
| `tools/fixtures.py diff --base <engine at c877307> --new <engine at the tip>` | **0 differing pixels** on all eleven entries | nothing is switched off, and a hidden material's slot moves no picture |
| `tools/verify-activation.sh` against the engine at `c877307` | FAILS at step 1 | `"Active"` is an unknown key there: the control that shows the check can fail |
| both games' own suites | the same verdicts and counts as against the engine they pin | neither uses the changed API; the four Penumbra suites and the Magic Portals list below are where a hidden quad's slot would show |
| the editor walk (L5) | every line of it as written | the one thing no gate in the cloud drives |

## The checklist

### L0: Wave 0 first, in the order its own files say

The twelve files in the table at the top each have a numbered checklist and an empty Outcome. Do them before anything below, in this order: E0, F3 (the pinned shader
compiler, on the owner's PC; it decides whether the committed `.spv` are the pinned compiler's), F8 and F13 (the GPU-pass harness and the fixture pictures, whose
baselines L4 below compares against), S4, S6, S7, S8, S9, S22a, S28, HU17. Where one of them is red, S5's own legs below that read the same machinery (a picture, a replay pin, the
ABI gate) are not evidence of anything until it is understood: say so in the Outcome and continue only with the legs that do not depend on it. Nothing below needs the shader work:
S5 writes no GLSL and no `.spv`, and `git status -- assets/shaders` is empty at this tip.

### L1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 81 entries (79 suites and the two scripts `test_shaderlock` and `test_reporttext`). `test_device` and
`test_gpupass` Skipped without a device or a window is the machine and not a pass. Two suites are new and two grew a great deal:
launch each once (Smart App Control may refuse a freshly linked one: "Not Run" with the exit code) and compare the last line with
the cloud's (`test_activation` also pins one hash, the pinned world with one entity switched off, `10547441812884072814`: a hash of integers and float bits, which MSVC must read the same): `test_prefabtree` and `test_activation` (new), `test_scriptabi` (the 14.5 cases), `test_serialize` (the three literals).
**`test_activation` must not end Skipped on a machine with an audio device.** Its audio leg starts a real voice, switches the entity
off and requires the voice to be gone; on a machine that cannot start one it says `NOT CHECKED here` and the suite exits 77. If it
is Skipped on a laptop with working speakers, that is a finding about how the engine starts a voice there, not a pass. `test_scriptabi`
holds one wall-clock check from S4 (the depth of `getWorldPosition`); if it fails, run it again before calling it a finding and say what
the two times were. Build the plugin with warnings as errors: `cmake --build build --config Release --target GameScripts` (no
warning under `/W4 /we4244 /we4267`; it is built against 14.5 now, and `test_hotreload` loads it).

**The fix pass's cases, in the same run.** `test_prefabtree` now saves, instantiates and clones a 16384-entity tree (a second on the cloud box in Release; on MSVC Debug it is the slowest case: say how long the suite took, and that it
stayed under the 300-second limit); `test_speed` holds exact zeros where it can count allocations (Release, no sanitizer: MSVC Release counts, Debug prints "not counted" and asserts nothing, which is not a pass either way);
`test_activation` has a case that needs no audio device (a made-up voice handle, `failedToLoad` telling the two branches apart) and must PASS on every machine, beside the leg that watches a real voice stop, which still must RUN
where there is a device; `test_simdriver` makes 1794 checks in a tree with the plugin beside it (1780 without), and `test_uicanvas` has a case that holds the layout of a scene with nothing switched off.

**A failure means:** a suite that fails only on MSVC is a finding about the compiler, not a flake: report the first failing assertion verbatim. `test_serialize`'s three literals
are the likeliest (number formatting); `test_prefabtree`'s bit comparisons of a copied transform are the next (MSVC's float printing at `max_digits10`).

### L2: The replays, MSVC and across the CPUs

The eleven pins of `tools/check.sh replay`, through the PowerShell twin where it has one:

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/TimeStutter.scene -ExpectCheckpoints "0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f"
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/RandomWalk.scene -ExpectCheckpoints "0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823"
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/SignalDemo.scene -ExpectCheckpoints "0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573"
```

Expect each to reproduce and to catch its corrupted checkpoint, and **the values to be the ones above, which S5 does not move** (they are
the pins of `tools/check.sh replay`, which the cloud ran: all eleven, exit 0). The corpus lines K9 to K12 (the parented and interpolated
worlds) and the rest of the eleven run through `bash tools/check.sh replay` in Git Bash on the same machine. **Across the CPUs**, record on one laptop and replay on the
other, both ways, as the S7 handoff's T2.3 does for `TimeStutter`: S5 adds nothing that depends on the CPU, and this is the cheapest place to find out
that the new code did not introduce something that does (`test_determinism` and the destroy-order case of `test_scriptabi` read indices, not
addresses).

**A failure means:** a moved checkpoint is a bug in this change or in the machine, and never a value to re-pin: run the same line at `c877307` on the same machine first (the recipe of the S4 handoff). If `c877307` and the tip differ, bisect over the nine commits of the branch (`git log --oneline c877307..HEAD`).

### L3: `physics_bench`, before and after, on the same machine

An inactive entity must cost one branch per system and move no order. Build the benchmark at the base commit and at this tip with the
same compiler and compare the three checksums (they are MSVC's own, not GCC's `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`):

```
git worktree add ../s5-base c877307
cmake -S ../s5-base -B ../s5-base/build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake -B build -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build ../s5-base/build --config Release --target physics_bench
cmake --build build --config Release --target physics_bench
..\s5-base\build\tools\bench\Release\physics_bench.exe
build\tools\bench\Release\physics_bench.exe
```

Expect the same `checksum` on all three lines. The milliseconds may differ by noise; record both.

**A failure means:** a different checksum between the two builds on one machine is a finding about the skip sites in `PhysicsSystem.cpp` (they are one branch each and must change no order); report which of the three scenes moved first.

### L4: The picture, on each laptop

```
bash tools/verify-activation.sh --exe build/Release/SupersonicEngine.exe --selftest
python tools/fixtures.py diff --base ../s5-base/build/Release/SupersonicEngine.exe --new build/Release/SupersonicEngine.exe
```

(There is no PowerShell twin of `verify-activation.sh`; Git Bash runs it.) Expect `verify-activation: a switched-off subtree, sun and HUD draw exactly what the scene without them draws; switched on, they do not.` (three triples: `[subtree]`, `[sun]`, `[hud]`, each `identical`, `identical`, `different`) on BOTH laptops (the AMD 780M and the RTX 3060), and `fixtures.py diff` to
report every entry `identical` (0 differing pixels): nothing in those scenes is switched off and none holds a hidden scrolling material. Also render
`MainScene` (120 frames, 1280x720) and `AllPasses` (40 frames) with the old and the new engine on the same machine and compare the PNGs
byte for byte, as the card's verification says. **The control, once**: run the same script against the engine built at `c877307`
(`--exe ..\s5-base\build\Release\SupersonicEngine.exe`): it must FAIL at step 1, because `"Active"` is an unknown key there and the
switched-off scene draws as the active one. A picture check that cannot fail proves nothing.

Where F13's local run recorded a baseline for that GPU (`tests/fixtures/baseline/<device>.json`), also `python tools/fixtures.py check --require-validation --exe build-check/validation/SupersonicEngine`
(Wave 0's step): **every md5 as recorded**, since S5 moves no picture. Without a baseline it says NOT CHECKED and exits 77, which is the F13 handoff's to fix and not this one's.

**A failure means:** a `fixtures.py diff` entry that is not identical is a picture S5 moved when it meant to move none; `--png-dir` keeps both sides for the eyes. A control that does NOT fail against `c877307` means the check has become blind: do not accept the tip's pass.

### L5: The editor, by a person (the only thing no gate drives)

Open `tests/smoke/activation_active.scene` in the editor (File > Open), without pressing Play. Write what you see against each line.

1. **The Active checkbox.** Select *Pool* in the hierarchy. The Inspector has an *Active* checkbox under the name, ticked. Untick it: everything under
   *Pool* goes at once (the red sphere, the blue wall and the shadow it casts, the red point light's glow on the floor, the reflection probe's effect), and the
   viewport shows what opening `activation_deleted.scene` shows (the same scene with the five children not there at all). Tick it: they come back, and
   the viewport does not slide or flicker. (The scene's *Pooled Camera* is a primary camera; the editor viewport uses the editor's own camera, so it does not show here: step 9.)
2. **Dimmed rows.** With *Pool* off, its row in the hierarchy is dimmed; expand it: every child row is dimmed too. Select *Pooled Sphere*: the Inspector shows
   its own *Active* ticked and a note, "(off: a parent is switched off)". The statistics panel reads `Entities: 12 (1 inactive)`.
3. **Not clickable in the viewport.** With *Pool* off, click where the sphere was: nothing is selected. Select it in the hierarchy: it is selectable there.
4. **One undo step.** Edit > Undo after step 1: the box is ticked again and the objects are back; Redo: off. One step, not one per child.
5. **Delete versus Delete (keep children).** Tick *Pool*. Right-click *Pool* > *Delete (keep children)*: the status line says `Deleted 1 entity.`, the five children
   are now roots where they stood (nothing moves). Undo. Right-click *Pool* > *Delete Entity*: `Deleted 6 entities.`, all gone. Undo: all back, with the hierarchy.
   Press Delete with *Pool* selected: the same as *Delete Entity*. The menu item *Delete (keep children)* does not appear on a row with no children.
6. **Ctrl+D on a subtree.** Select *Pool*, Ctrl+D: `Duplicated 6 entities.`, a *Pool Copy* with its five children appears in the same place (the scene looks
   unchanged because the copy sits exactly on the original), and moving *Pool Copy* in the viewport moves its five children with it. Undo removes all six.
7. **Ctrl+D on a jointed entity.** Add a Distance joint to a sphere, set its Connected Body to *Floor*'s entity (or any other entity outside it), Ctrl+D the sphere: the copy's
   joint is hung from the SAME entity (read the Inspector), not from the world point. Then add a second sphere under it, hang the second from the first, Ctrl+D the first:
   the copy of the second is hung from the copy of the first.
8. **Save as Prefab, three levels, placed twice.** Right-click a root that has a child and a grandchild > *Save as Prefab*: the status line says
   `Saved prefab to assets/prefabs/<name>.prefab (3 entities).`. Double-click the prefab tile twice: two roots, each with its own child and grandchild, and the
   root selected after each. Save a CHILD of a rotated, scaled parent as a prefab and place it: it stands where the original does, not rotated or scaled
   as its parent-relative numbers would have it.
9. **Play and Stop.** Press Play with *Pool* off: the sphere and the wall are absent, nothing of *Pool* collides, casts or lights, and the view is the scene's *Main Camera*,
   because *Pooled Camera* is switched off with its parent. Press Stop: *Pool* is off again, as it was. Now tick *Pool* and press Play: the red sphere and the wall are
   there; write down which of the two primary cameras the view is (the cloud did not look at which one `FindPrimaryCamera` meets first with both active, and no gate holds it).

**A failure means:** write what you saw against the line number. The cloud drove none of this, so a line that differs from what it says is the cloud's claim being wrong and not a regression.

### L6: Both games' own suites against this engine

Neither game uses the changed API (the card's search; not re-run here, no game repository in the cloud). Run them against the new engine at their pins and
record any that move. **Penumbra: `test_pn_render_particles`, `test_pn_render_textures`, `test_pn_render_lights`, `test_pn_render_pause` first** (the card
names them because its pooled quads are hidden with `isVisible = false` and a hidden quad no longer holds a UV slot; `test_pn_render_particles.cpp:350`
asserts `HasUvTransform()` is false for a hidden quad and `test_pn_render_textures.cpp:499` for a fresh visible one; both should keep passing). **Magic Portals:
`test_mp_layer`, `test_mp_pictures`, `test_mp_effects`, `test_mp_sprites`, `test_mp_contact_order`, `test_mp_hinge` and the route suite** (its effect quads
are hidden with `isVisible = false`, and the physics gather order is untouched). Their pictures must not move.

**A failure means:** a game suite that moved is the most important finding of this handoff: the card claims neither game uses the changed API and the one visible effect is slot pressure; record the suite, the assertion and the commit, and do not touch the game.

### L7: `spawn_bench`, once, on one laptop

```
cmake -B build -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build --config Release --target spawn_bench
build\tools\bench\Release\spawn_bench.exe
```

The cloud measured reuse at **1.21x** (196.9 ms against 163.3 ms for 10,000 four-entity spawns) and the gate for building a pool is 2x. Expect the
same side of the gate on a real machine (a real allocator is slower than a shared box's, so reuse may look better; if it reaches 2x the card says to build the pool, and
that is a decision to bring back, not one to take here).

**A failure means:** nothing fails; this is a measurement. A ratio of 2 or more on a real machine is the signal that the pool is worth building, and the card's decision (not built) is then reopened by the owner, not here.

### L8: The ABI, once

`GameScripts.dll` is rebuilt against 14.5 and must load in the engine (the console says `[HotReload] loaded GameScripts... `). The sample has no world call of
its own; the three slots and `destroyEntity` are exercised by `test_scriptabi`. A plugin built against 14.4 (an older checkout's `GameScripts.dll`) must still load
in this engine, and the new `GameScripts.dll` must be refused by an engine built at `c877307` (14.4): the message names both versions.

**A failure means:** a 14.4 plugin refused by this engine is a break of the minor rule (a plugin of an earlier minor must load); a 14.5 plugin accepted by the 14.4 engine means the gate's minor is not what the header says. Report both messages verbatim.

### L9: The validation layers, the one gate the cloud box could not run

`tools/check.sh validation` needs `VK_LAYER_KHRONOS_validation`, which was not installed on the cloud box that built this card (`vulkan-validationlayers` is a package it
did not have), so it was NOT RUN there: the run says "Validation was NOT checked" and fails, by design. S5 changed `VulkanRenderer::syncProbes` (an inactive probe takes the over-cap branch)
and the draw gathers; with the layers on, nothing about them should be reported.

```
bash tools/check.sh validation        # on Windows with the SDK: the device suites with SUPERSONIC_ENABLE_VALIDATION=ON, as the S22a handoff says
build-check/validation/SupersonicEngine --hidden --frames 40 --fixed-step --window 1280x720 --scene tests/smoke/activation_active.scene --screenshot build-check/validation/l9-active.png
build-check/validation/SupersonicEngine --hidden --frames 40 --fixed-step --window 1280x720 --scene tests/smoke/activation_inactive.scene --screenshot build-check/validation/l9-inactive.png
```

Expect `validation: active, 0 error(s) reported` from the device suites and `[Engine] Clean exit with validation active.` from every engine run, the two scenes above included (the second has a switched-off
probe, which takes the over-cap branch of `syncProbes`, and a switched-off camera and light). The two scenes are run by the engine itself and not by `tools/verify-frames.sh`, which also requires a later frame to differ: they are still
scenes. **A failure means:** a validation message that names a probe, a descriptor set or a pool slot is the new `resolvedSlot = -1` branch
or the UV slot change reaching the GPU wrongly: report the message and the frame.

## Decisions that are the owner's, and the default taken

1. **`destroyEntity` cascades** (ABI and editor). Default: yes, as Unity and Godot do, with *Delete (keep children)* in the editor and no
   ABI switch. The header's own rule calls a change of what a function answers a MAJOR bump; this one is taken as a minor and says so
   (14.5's entry, the second deliberate exception after 14.4's cursor value). The alternative is a new slot for the cascading destroy with
   `destroyEntity` left as it was. Neither game calls it.
2. **The minor is 14.5**, the next free when the step was reached; the plan's table gave S5 and S6 one minor (14.6). Another lane that took 14.5
   too makes this a renumbering, and every line of this card's header text is in its own block.
3. **`setActive` resolves two disagreeing scripts as "inactive"** (every switch-on before every switch-off), the S4 order-independence rule, not
   the card's "in call order".
4. **Pooling needs no engine type**: activation plus your own free list (README documents it). A `PrefabPool` is not built unless `spawn_bench`
   on a real machine says at least 2x.
5. **Lookups still find inactive entities** (by name and by group), so a script can find a pooled entity to switch it on. Unity's `Find` does not.
6. **A scene whose only camera or only sun is switched off renders as a scene without one** (the editor camera; no ambient from a sun).
7. **One script's own `setActive(e, 0)` then `setActive(e, 1)` ends OFF** (the review fix pass found it: the queue's order-independence applies to a single script's calls too, and "the last call wins" is not the rule).
   Default: kept and documented (header, README, ARCHITECTURE; `test_scriptabi` pins both orders), because per-script order needs the ABI function to know which script is calling, which it does not today (`opaque` is the
   registry): a current-caller id set around each script's `update` would make the rule "ordered by script id, then by call", still order-independent. A pool that hands a just-released entity out again in the same pass
   is the case that bites, and the README says to hold it to the next pass. Owner's call.
8. **A tree prefab may be deeper than 4096.** The collector no longer stops there (a destroy that did left the tail of a chain alive), and `ValidateTree` limits the COUNT only, as it did. `IsActive` and `IsDescendantOf` still
   stop at 4096 steps up, so an entity deeper than that under a switched-off ancestor reads as active. Default: leave it (nothing builds such a chain); the alternative is a depth check in `ValidateTree` and the scene loader.

## Outcome

(empty until the local run)
