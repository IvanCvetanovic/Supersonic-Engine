# Local verification handoff: the animation gameplay set (S18, steps 1 to 6), 18 December 2026

**Read this first if you are the agent asked to verify S18 on the owner's PC and laptops.**
It says what S18 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and
never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each
machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S18](2026-11-27-plan/cards/S18.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane B, on branch `wave3/b`, on top of `58e2008` (the Wave 2 tip). **The code to verify**
is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real GPU, in the editor with a mouse, or in a game: the cloud has no GPU, no eyes, no pointer and no
game with a skinned character in it.** Everything below that says "look" or "click" is the part that is yours. The commits are listed in the card's As built and the tracker row; the steps:
card, step 1 (easing and tween), step 2 (sprite events and `finished`), step 3 (skeletal events and `finished`), step 4 (sockets), step 5 (the script ABI's animation block, 14.12, the sample
`AnimationDemoScript`, the scene `AnimationDemo` and its replay pin), step 6 (the Inspector's sections and the documentation), then the closing commits (the mutation pass and the tests its survivors asked for; the card's As built, the tracker row and the table of what the cloud checked in this file), then a review and fix pass (an independent review of the six steps: fourteen findings, all fixed or corrected; the card's As built has its table, and the entry at the top of UPGRADING.md's S18 entries is its record). **If you read this file before that pass, two things changed under it: the script ABI's animation block has no skeletal read (L6 is a layer's job only), and the Inspector's joint combo lists a joint a socket cannot reach as disabled (L5 step 2 has a line for it).**

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s18`), and do not edit the sections above it.

## What S18 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has six S18 entries (steps 6 to 1, newest first); ARCHITECTURE.md 8g is the one place that explains the set. In short:

- **Nothing a game already has moved.** No replay pin, scene key, picture, default or bench checksum changed. `SpriteAnimationSystem::Advance` and the order of `SpriteAnimationSystem::Update` are bit for bit as they were:
  `test_sprite`'s "every rate advances as it always did" is unedited and green. The tick gained two statements INSIDE its `sprites` block (`SpriteEvents::Collect` before the flipbooks, `TweenSystem::Update` after), so
  the twenty step names are unchanged. Tween state is hashed only while a `TweenComponent` exists.
- **Sprite events and `finished`** on the tick: a flipbook names cells (`SpriteEventsComponent`, scene key `SpriteEvents`); a script or a layer reads what this tick entered by QUERY (`AnimationEvents`).
- **Skeletal events and `finished`** on the FRAME clock, from a sidecar `<model path>.events.json`: for a footstep sound and a dust puff, never for a hit. Not in the hash, not in a replay, not run by the headless host.
- **Tweens and easing** on the tick: 31 curves held bit for bit to a Python transcription; position, rotation, scale, tint, camera height and a script's state value; once, looped or ping-ponged.
- **Sockets** (`BoneAttachComponent`, scene key `BoneAttach`): a prop rides a named joint of a skinned entity, as a presentation pass after the pose is evaluated; `Restore` puts the matrices back at the
  top of the next frame so the tick never reads one.
- **Script ABI 14.12**: `ctx->animationEx`, 11 slots after an opaque (no skeletal read: the review pass took them out, a tick script must not read the frame clock), and the 32-byte `SupersonicAnimationEvent`.
- **The Inspector** edits the keys and the socket and lists the running tweens.

**Values that moved on purpose: none.** One value was ADDED: the new replay pin `PIN_ANIMATIONDEMO` in `tools/check.sh`, `assets/scenes/AnimationDemo.scene`, checkpoints
`0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f`, recorded at the commit that added the scene by `SupersonicHeadless` and the windowed app, plain and as a packaged game,
on GCC 13.3 (Linux x64), with both corrupted-checkpoint controls caught. `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`; the bench's four checksums are untouched (no physics or transform code changed).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise. The logs are in `/home/user/w3-evidence/S18/` on the cloud box and are not in git.

| Gate | What it showed |
|---|---|
| Every new case failed first | against stubs with the final signatures or the previous code, each suite's log kept: `test_tween` 435 checks and 236 failures, `test_simdriver` 1969 and 8, `test_sprite` 128 and 19, `test_skeletal` 271 and 56, then 291 and 1, then 372 and 40, `test_scriptabi` 1221 and 97, `test_scripts` 318 and 3, and the Inspector case 401 and 7, none of them a crash |
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (at the closing commit) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 93 entries: 91 passed, 2 Skipped by their own lines (`test_inputmap`, no comma locale; `test_hotreload`, the cloud runs as root), 0 failed. `test_tween` 562 checks, `test_sprite` 203, `test_skeletal` 465, `test_scripts` 332, `test_scriptabi` 1227, `test_undo` 386, `test_simdriver` 1973 (counts at the review pass; the first closing commit had 553, 166, 438, 332, 1246, 349-check `test_undo` and 1973) |
| `tools/check.sh docs` | passed |
| `tools/check.sh replay` and the simulation corpus | every pinned recording reproduced as before, both corrupted-checkpoint controls caught; the corpus's 29 lines identical to the Wave 1 base in every file (70), and byte-identical between two runs of this build |
| `tools/check.sh headless`, `frames`, `speed`; `tools/fixtures.py diff` | the link check passed with every control held; `frames` passed; the four speed scenes' `[Counts]` and `[Sim]` equal `counts.json` exactly (milliseconds not compared); 11 of 11 fixture pictures identical to the Wave 1 gate's engine |
| Clang 18.1.3, `-Werror`, its own tree | every target builds with no warning; 93 `ctest` entries, 91 passed and the same 2 Skipped; the six touched suites report GCC's check counts to the check; `SupersonicHeadless` built by Clang records `PIN_ANIMATIONDEMO` exactly (a second compiler and standard library on one CPU, which is not the proof L2 asks for) |
| The mutation pass | 158 hand-written mutants: 153 killed, 5 alive and argued equivalent; 547 statement deletions over every line S18 added: every survivor killed, argued, or (the hash fold's domain word) killed by the replay pin. The README of `2026-12-18-s18-mutants` has the tables, the reasons and the tests the survivors asked for; its "review pass" section has 21 more mutants and two sweeps for what the fixes changed |
| The review and fix pass | the card's As built has the table of the fourteen findings and its gates: the whole tree 93 entries (91 passed, 2 Skipped, 0 failed), the replay pins (all five) and the corpus (70 files) unmoved, the headless link check, the timing test 0 of 90 failures under load where it failed 4 of 30 |
| The new replay pin | recorded identically by `SupersonicHeadless` and the windowed app, plain and packaged, both controls caught at tick 180 and tick 60 |
| `tests/smoke/socket_prop.scene` as a packaged game on lavapipe | the blue cube is drawn beside the upper segment and moves between frame 4 and frame 40 with the bend; the two pictures differ (md5 `31da6f2e650b400d86d9854b0ebd3704` and `6c854fbc31611023b204b58c4f02d216`, a same-machine record and not a pin); no `SocketSystem` warning |

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **The new replay pin and the hash of the sample scripts on another compiler or CPU** | Only GCC on x64 recorded `PIN_ANIMATIONDEMO`. The easing curves are `+ - * /`, `sqrt` and DetMath in double rounded once, so another conforming build should agree, but nothing has proved it on MSVC, Clang with libc++, arm64 or Apple silicon. A difference is a finding (a fused multiply-add the build allowed, an x87 build), never a value to re-pin | L1, L2 |
| **MSVC**, a **Debug** build with the CRT's asserts, and `test_hotreload` as a user who cannot write into the plugin folder | Nothing was built with MSVC; the cloud runs as root so `test_hotreload` ends Skipped | L1 |
| **The hot-reload swap of `GameScripts` with `AnimationDemoScript` running** (the Windows-specific leg) | No Windows box. `test_hotreload` checks the swap; no suite swaps a plugin whose script owns tweens | L3 |
| **A socketed prop on a real GPU and under the validation layers**, and whether it is in the hand and not beside it | Lavapipe drew `tests/smoke/socket_prop.scene` (a cube follows the Upper joint of the test rig as the Bend clip plays; pictures differ between frames 4 and 40) and its layers are clean, but a software rasteriser says nothing about a real driver's synchronisation, and a two-joint test tube is not a hand | L4 |
| **The Inspector with a mouse**: Add Event, Remove, editing a frame and a name, the joint combo, the offset drags, the Remove Component menu on Bone Attach, Ctrl+Z over each | A headless ImGui frame draws the panel and shows it changes no number when nobody touches it, but cannot click | L5 |
| **A footstep from a real model and its sidecar**, heard or counted by a real game | The suites run the sidecar against a fixture rig and a stepped clock; no game with a walking character was available. The sample plugin does not read skeletal events | L6 |
| **What a tween looks like**: the curves, OutBack's overshoot, the ping-pong and the loop's jump back, the tint, in a window | Numbers are pinned; whether a curve feels right is an eye's | L7 |
| **Magic Portals' and Penumbra's suites against this engine** | Neither repository is on the cloud box and neither may be edited. Neither uses the script plugin ABI, the editor or the new components | L8 |
| **A sprite flipbook of a real game with events authored on it** | `AnimationDemo` runs one on a cube; no real sprite sheet | L7 |
| **Tick-driven skeletal animation** (a pose that is a function of the tick) | Not built: the card's default makes skeletal events and sockets presentation only. It is the plan's HP5 | none |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | every entry passes (`test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_activation` and `test_inputmap` may end Skipped as in the cloud); `test_tween` 562 checks, `test_sprite` 203, `test_skeletal` 465, `test_scriptabi` 1227, `test_scripts` 332 (a build without the plugin runs fewer: its floor is 230), `test_undo` 386, `test_simdriver` 1973 (1959 with no plugin beside the binary, which is its floor) | the counts are the cloud's; a platform may differ only in a Skipped leg, never a failure |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs | S18 adds statements to the tick that do nothing for a world with no tween and no event track |
| `AnimationDemo` replay | `0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f` on every machine | tween arithmetic is IEEE and DetMath; the sample script's state is hashed |
| the socket scene, hidden, twice | the same PNG byte for byte; no `SocketSystem` warning in the log | deterministic on one machine |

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

Git Bash is the same. Expect zero warnings and every entry passing in each configuration, with the counts of the table above. **What a failure means:** a `test_tween` golden that differs is the easing
curve's bits on MSVC (the finding is the first differing kind and input, and whether `/fp:` flags or contraction explain it); a `test_skeletal` socket or event check that differs is a float-order
difference in the joint matrix or in `Crossed`; neither is ever fixed by editing the table `tools/easing_ref.py` wrote.

### L2: The replay pins, on each machine and compiler (Windows, both laptops, and one Clang or libc++ build if you have one)

```
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/AnimationDemo.scene -Frames 180 -ExpectCheckpoints "0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f"
```

```
bash tools/verify-replay.sh --headless --exe build/SupersonicHeadless --scene assets/scenes/AnimationDemo.scene --expect-checkpoints 0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f
bash tools/verify-replay.sh --scene assets/scenes/AnimationDemo.scene --window 320x180 --expect-checkpoints 0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f
```

Expect each to end with the round trip reproduced and both corrupted-checkpoint controls caught (the last, and tick 60). The sample plugin must be built beside the program (`GameScripts`); without it the
script says NOT CHECKED. Then run the four existing pins the same way and expect their checkpoints unchanged. **What a failure means:** the same list printed under "actual:" is the new machine's
number. A difference in the AnimationDemo line only is the easing, the tween step or a sprite event on that compiler: a finding to bring back with the first tick where it differs.

### L3: Hot-reload of `GameScripts` with the animation script running (Windows)

```
.\build\Release\SupersonicEngine.exe --scene assets/scenes/AnimationDemo.scene
```

With the engine running (press Play), in another terminal: `cmake --build build --config Release --target GameScripts`, twice. Expect the statistics panel's reload count to go up each time, no crash, the log to
show `[HotReload] loaded GameScripts ... with 21 script(s)`, and the cube `TweenProp` to keep ping-ponging between x = -3 and x = 3 (a reload re-registers the scripts and keeps every entity's state; a tween is data
on the entity, not code, so it survives). **What a failure means:** a crash on reload is the plugin holding a pointer to the engine's animation block across the swap, which would be a bug in
`MakeBlocks` (the block lives for the pass); a cube that stops is a tween the swap discarded.

### L4: A socketed prop on a real GPU (both laptops), plain and under the validation layers

```
build\Release\SupersonicEngine.exe --hidden --frames 4 --fixed-step --window 640x360 --scene tests/smoke/socket_prop.scene --screenshot C:\abs\socket_f4.png
build\Release\SupersonicEngine.exe --hidden --frames 40 --fixed-step --window 640x360 --scene tests/smoke/socket_prop.scene --screenshot C:\abs\socket_f40.png
```

(Run them as a packaged game, as `tools/fixtures.py` does, to get the game's picture rather than the editor viewport's: a `game.manifest` with `{"Game": true}` beside a copy of the executable.)
Expect a tan bent tube (the test rig) and a small blue cube beside the upper segment's end, which MOVES between the two pictures with the bend (on the cloud the cube was at about (345, 128) in the
first and (340, 103) in the second, in a 640x360 picture); no `SocketSystem` line in the log; each picture identical on a second run; with the validation layers on, `[Engine] Clean exit with validation active.`
and no VUID. **Eyes:** is the cube where the joint is, at the offset `(0.5, 0.3, 0)` of the Upper joint's space, and does it turn with the upper segment? Then in the editor: open the scene, select `Prop`, change the
joint to `Lower`, then to a name that is not a joint, and watch the red line and the prop snapping back to its own transform. **What a failure means:** a prop that stays at (100, 100, 100) is the pass not
running (the frame's order: `Apply` after `EvaluatePoses` after `SyncResources`); a prop that jitters against the tube is the pose and the socket being evaluated on different clocks.

### L5: The Inspector with a mouse (both laptops)

In the editor, with `tests/smoke/socket_prop.scene` and then `assets/scenes/AnimationDemo.scene` open:

1. Select `SpriteStrip` (AnimationDemo). In Sprite Animation, scroll to EVENTS: two keys, frame 1 `step` and frame 3 `land`. Click Add Event: a third row appears on the current frame, named `event`. Type a new
   name into it; drag its frame past the run's four cells (the orange line says it never fires); click Remove on all three and watch the section lose its rows. Save and open the scene file: with no
   keys there is no `SpriteEvents` key; with keys there is.
2. Select `Prop` (socket scene). In Bone Attach: the combo lists the rig's two joints; the offset drags move the cube; Ctrl+Z undoes each step and Ctrl+Y redoes it; right-click the header, Remove
   Component, then Add Component > Bone Attach and give it a joint again. (Review pass: the combo's rows have ids of their own, `label##joint<index>`, and a joint a socket cannot reach is listed disabled, as
   `(unnamed joint N)` for a joint with no name and `name (joint N, the same name as joint M)` for a later joint of a name an earlier one has, because a socket finds its joint by name and the first wins. The
   test rig has neither, so to see them rename one joint node of a copy of `bender.gltf` (a joint's name is its glTF node's name) to the other's or to nothing: open the combo, look at both rows, click the disabled one (it must do nothing), click the other (it must pick).)
3. Select `TweenProp` during Play (AnimationDemo): a "Tweens (running)" list shows the position, scale, tint, state and spin tweens with their easing names and elapsed time advancing; Stop: the list
   disappears and the cube is back where the scene put it.

Expect each to behave as written, and selecting an entity without touching anything to leave the editor's title without a `*` (no edit recorded: the offset rotation goes through degrees and is written
back only when edited). **What a failure means:** a `*` after only selecting is a number the panel rewrote; a click that does nothing is a widget id clash (the keys use `PushID` of their index).

### L6: Skeletal events from a real model (any machine, a game with a walking character or by hand)

Write `assets/models/bender.gltf.events.json` beside the fixture rig:

```
{ "events": [ { "clip": "Bend", "time": 0.5, "name": "footstep" } ] }
```

Run the editor on `tests/smoke/socket_prop.scene` with a layer that prints `skeletal` entries from its `OnUpdate` (none is shipped; a script cannot read them, since the review pass took the
skeletal reads out of the script ABI; a game's layer calls `FindAnimationEvents(registry)`). Expect one `SkeletalKey` entry named `footstep` per lap of the clip, none while the animator is paused, and a `[ClipEvents]` line in the log saying `1 event(s) attached`. Delete the sidecar
afterwards. **What a failure means:** a lap that fires twice or never is `ClipEvents::Crossed`'s interval at a frame rate the suites did not cover (note the frame rate).

### L7: What a tween and a flipbook event look like (eyes)

```
build\Release\SupersonicEngine.exe --scene assets/scenes/AnimationDemo.scene
```

Expect: the cube `TweenProp` slides between x = -3 and x = 3 and overshoots at each end (easing 23, OutBack, ping-pong, two seconds a way), grows in scale from 1 to 1.5 and jumps back (a loop), shifts colour (easing 15,
InOutSine), and turns once round every few seconds (a once tween the script restarts); the strip `SpriteStrip` runs its four cells at 6 frames a second and the script counts a step on cell 1, a land on
cell 3 and a finish, restarting the run. **Eyes:** does the overshoot read as a spring, does the loop's jump back look like a
cut, does the ping-pong turn smoothly?

### L8: Magic Portals and Penumbra (the games)

Neither is on the cloud box. Magic Portals depends on `SpriteAnimationSystem::Advance` and the order of `Update` (pin `1fc77be`): move its engine pin to the tip of this branch and run its suites;
expect none moved. Penumbra (`1a05128`): the same; expect none moved. **What a failure means:** a moved test is the most important finding of this document: say which suite and what it compared.

## Outcome

(empty: to be filled in by the verifying agent, on a branch.)
