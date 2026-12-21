# Local verification handoff: navigation (S24, steps 1 to 6, the close-out), 21 December 2026

**Read this first if you are the agent asked to verify S24 on the owner's PC and laptops.**
It says what S24 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a
finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); record each machine's OS, CPU, GPU,
driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S24](2026-11-27-plan/cards/S24.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 5 lane A, on branch `wave5/a`, on top of the Wave 4 integration tip
`7073b2c`. **The code to verify** is the tip of that branch at which this file exists. **Nothing here draws anything the cloud could look at, and nothing here is in the tick**: S24 is
pure functions of a grid and a registry, so what the cloud could not do is mostly "another compiler" and "another CPU". The commits:

| Commit | What |
|---|---|
| `c3e1a6c` | the card |
| `70f09ca` | steps 1 and 2: `NavGrid::FindPath` (A* with an ordered-bucket open list), `PathBuffers`, the header's ENTER corrected to LEAVE (wording only), `tests/NavFixtures.hpp` |
| `6e68315` | step 3: `LineOfSight` (an exact integer supercover and the price of the digital line), `Smooth` (cost-aware, idempotent), `NavBounds::CellCenters`, the Python reference (`nav_reference.py`) |
| `0262dc2` | step 4: `NavStampOptions` (layer mask, an open height window, capsules, hulls through the caller's cache, the XY plane) |
| `71f6987` | step 5: `NavSystem::Publish`, `Published` and `RegisterContributor` (a grid in the replay oracle), the `test_determinism` cases and the two pinned path hashes, the `test_replay` case |
| `4267e1c` | step 6: `NavSystem::FindRoute` (`NavRoute`) and `NavSystem::DrawPath` |
| `9d5d419` | the mutation pass (28 mutants) and the statement sweep (69 rows), with the five tests they asked for |
| the closing commit | the mutants' README, ARCHITECTURE section 12, README, UPGRADING, the card's As built, the tracker row and this file |
| `9230d4a` | review: a collider at an infinite height was dropped by the DEFAULT stamp (an infinite window bound is not compared) |
| `277a7a2` | review: a capsule's local centre and a hull's offset bounds held by cases |
| `c771dab` | review: the third pinned waypoint hash, off an origin that is not exact in binary |
| `975f1ea` | review: the widths of a step, of f and of a line, and the search number's wrap (`NavGridTestAccess`, `RandomGridWide`) |
| `e0c57a7` | review: what `Smooth`, `FindPath` and the hash cost, written down and held as cases (the digital-line limit is a characterisation) |
| `9e30772` | review: the review's mutants (M29 to M39, M32b), `test_nav`'s floor 482 |
| the review's closing commit | the card, tracker, UPGRADING and this file, corrected for the above |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Append your results to the Outcome at the foot, on a branch (`local-verification-s24`),
and do not edit the sections above it.

## What S24 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one S24 entry. In short: **additive, nothing existing changed what it does.** A game that calls none of it sees no difference; the engine registers no
contributor, so no recording, checkpoint or corpus trace moved (nothing in the tick calls any of it). The new calls are made from a game's own layer or script, never by the engine.

- `NavGrid::FindPath(start, goal, buffers)`: an A* whose cost is exactly `DistanceAt(start)` after `Build({goal})`, with counts (`expanded`, `generated`) that pin its tie-breaks.
- `LineOfSight`, `Smooth`, `NavBounds::CellCenters`, `NavSystem::FindRoute`: the path turned into a few waypoints, each shortcut priced by the digital line (one cell per step) no dearer than the stretch it replaces. The straight segment a unit walks can still clip a dearer cell the line does not visit (a case holds the limit); whether to refuse such a shortcut is an open owner decision, below.
- `NavStampOptions`, the defaulted fourth parameter of `StampColliders`: a three-argument call stamps what it always did (20 cells, hash `1641865468111848095`, read from the base commit's own code).
- `NavSystem::Publish` and `RegisterContributor`: a game's grid folded into the state hash, so a replay notices a wall written on another tick.
- **No ABI minor was taken** (14.16, `SupersonicScriptContext` 208 bytes): no script can reach any of it, by the card's own decision.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after; the other pins, the bench's four checksums
and the corpus are as they were. **New numbers to compare on your machines (they are the point of V2):** the paths of 240 seeded searches, `0xb5d74b8daa6d3242` over the integers,
`0x158cb161a9a4d2b1` over the waypoints' float bits and `0x2c298dbb6ba3e4a8` over the same waypoints placed off an origin and a cell size that are NOT exact in binary (-3.3, 0.7, 12.1 and 0.1), which
is the one a compiler that fuses a multiply and an add would move (to `0x7e8a9efa5b907cd1` under g++ with `-ffp-contract=fast`, measured on the cloud box); all three pinned in `test_determinism`
and reproduced by the independent Python reference `docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py`. **An owner decision is open and was not taken** (default no): `Smooth` could
refuse a shortcut whose segment clips a cell dearer than the digital line prices; that moves the two older hashes (`0xb5d74b8daa6d3242` to `0x910beb56df4466eb`, `0x158cb161a9a4d2b1` to
`0x82625591fced80db`) and so is its own commit (card S24, "Review and fix pass").

## What the cloud checked, and how far that goes

GCC 13.3, glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, as root, and again after an independent review pass of twelve findings (all real; commits `9230d4a` to `9e30772`); the full gate list with its results is in the card's As built and the tracker row. Evidence is in
`/home/user/w5-evidence/S24/` on the cloud box and is not in git. **Clang 18.1.3 builds every changed target without a warning and its three suites print GCC's counts and the same three
path hashes.** The mutation pass and the sweep are in [2026-12-21-s24-mutants/README.md](2026-12-21-s24-mutants/README.md).

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **MSVC**: that `NavGrid.cpp`, `NavSystem.cpp` and the three suites compile and pass | Only GCC and Clang were run here. The code is integer arithmetic on `int64_t` and `uint64_t`, a `std::map` and `std::vector`, and nothing platform specific | V1 |
| **A second CPU** (the PC's and a laptop's: AMD and Intel): that the two pinned path hashes are the same | One CPU model here. The search, the sight, the price and the smoothing are integers end to end, and `SupersonicCore` compiles with FP contraction off, so the float hashes (waypoints from `NavBounds::CellCenters`) are the ones that could differ, which is why they are kept apart from the integer one; the third is read off an origin where a fused multiply-add and a rounded one are different numbers, which the first float hash cannot see | V2 |
| **How `DrawPath` LOOKS** in a real window | Lavapipe renders lines, but nothing in the engine draws a route (a game calls `DrawPath`); the tests count the lines and check where each vertex is. A person looks | V4 (optional) |
| **Penumbra's and Magic Portals' own suites** against this engine | Neither repository is on the cloud box. Additive, so none should move | V5 |
| **A sanitizer run** | Not this lane's job: the orchestrator's `tools/check.sh asan` and `tsan` (no thread was added) | the orchestrator |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `test_nav` | `test_nav: 482 checks, 0 failures` on every compiler | nothing in it depends on the machine; a lower count means a block of cases fell out of `main()` |
| `test_determinism` | `test_determinism: 627 checks, 0 failures`; the line `[S24] pinned paths: 240 searches, 217 found, 204 shortened by smoothing, 3152 cells folded` | the three pinned hashes are CHECKED, so a moved one fails a named check |
| `test_replay` | `test_replay: 3390 checks, 0 failures` | one S24 case adds 292 to the 3098 of the base |
| the whole `ctest` | the same entries as the Wave 4 tip, every one passing (`test_hotreload` Skipped as root and `test_inputmap` Skipped without a comma locale are as before); S24 adds no suite | the three suites above are extended, not added |
| `python3 docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py hashes` | `integer path hash  b5d74b8daa6d3242`, `waypoint float hash 158cb161a9a4d2b1` and `waypoint float hash, origin and cell not exact in binary: 2c298dbb6ba3e4a8` (three lines) | the reference is a second implementation in Python (`selfcheck` compares its A* with a plain Dijkstra and must print `astar vs dijkstra disagreements: 0`) |
| the replays | `MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` and the other pinned scenes, unchanged on MSVC and on both CPUs | nothing in the tick calls the new code |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### V1: Build and the three suites, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Release --target test_nav test_determinism test_replay
ctest --test-dir build -C Release -R "test_nav|test_determinism|test_replay" -V
```

Git Bash is the same. Expect zero warnings and the three last lines in the table above. Then the whole tree: `cmake --build build --config Release` and `ctest --test-dir build -C Release --output-on-failure`
(Debug too, once: the checked STL and the CRT's asserts are on, and the new code indexes vectors; an abort is a finding). A failure in `test_nav`'s first group ("the oracle") is the search
and the field disagreeing about a cost on some pair of cells, and its message names the pair; a failure in `testTheDefaultOptionsStampExactlyWhatTheThreeArgumentCallAlwaysDid` is the default call's hash, which is
`1641865468111848095` for the scene in `tests/NavFixtures.hpp`.

### V2: The pinned path hashes on a second CPU (the PC, and each laptop: AMD and Intel)

```
ctest --test-dir build -C Release -R test_determinism -V
python docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py hashes
```

Expect `627 checks, 0 failures` and, from the Python, the three hashes as above. If the INTEGER hash differs on one machine, the search broke a tie differently (the ordered buckets are meant to
make that impossible); stop, that is the most important finding there is. If only the FLOAT hashes differ, and above all if only the THIRD does, a compiler contracted a multiply-add in `NavBounds::CellCenters` (the build is
meant to forbid it: `-ffp-contract=off`, `/fp:precise`); say which compiler and flags. The third is the one that sees it: the first float hash is read off an exact origin, where a fused and a rounded result are the same bits. Also run `SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay` on one of them (Git Bash, a display): every pin unmoved.

### V3: Timing, recorded and never asserted

`test_nav` prints `[S24] FindPath, 1024 x 1024 open, corner to corner: N ms, 1024 expanded of 1048576 cells (recorded, not asserted)`. The cloud box measured 6.5 to 6.9 ms. Write each machine's
number in the Outcome. A search that expands more than 1,024 cells there is a failure of the suite and not a timing. The review pass wrote down three costs the suites do not print (the cloud box, GCC 13.3, Release): `Smooth` on a long line with gaps, 2.0, 8.0, 36.5 and 204 ms at 568, 1,072, 2,080 and 4,096 cells; `FindPath` to a goal walled in on a million open cells, 239 to 277 ms with 1,048,572 expanded; `NavGrid::Hash` of a million cells, about 2.5 ms. They are in the headers and in ARCHITECTURE section 12 as measured on that box; if one machine is more than three times off, say so in the Outcome (a note, never a failure: nothing asserts them).

### V4: A look at `DrawPath` (optional)

Nothing in the engine draws a route. To see it, put this in a game's layer after it has built a grid, from `OnUpdate` (before the frame's overlay is drawn), with the editor open on a scene
that has a few boxes:

```
NavRoute route = NavSystem::FindRoute(grid, bounds, from, to, &buffers);
NavSystem::DrawPath(bounds, route.cells, shapes);                                   // the grid's path, in gold
NavSystem::DrawPath(bounds, route.smoothed, shapes, glm::vec4(0.2f, 0.9f, 1.0f, 1));   // what smoothing kept, in cyan
```

Expect lines between cell middles in the grid's plane and a ring round the LAST cell, so the goal can be told from the start. A ring on the first cell is a defect.

### V5: The two games' suites against this engine

Penumbra (pin `1a05128`) and Magic Portals (pin `1fc77be`) are expected to see nothing. Build either against this engine and run its suites; a changed count or a moved golden is a finding to
report with the test's name. Neither calls the new symbols today.

### V6: The open owner decision (not a verification)

Nothing to run. The card's "Review and fix pass" lists one decision this session did not take: a veto in `Smooth` for a shortcut whose segment clips a dearer cell than the digital line prices. The default
is no (the wording of every document says what the contract is now). If the answer is yes, it is its own commit: both older pinned path hashes move (`0xb5d74b8daa6d3242` to `0x910beb56df4466eb` and
`0x158cb161a9a4d2b1` to `0x82625591fced80db`, as measured on the cloud box with the veto written and then removed), UPGRADING gets the old and the new values, and V2 above is rerun on each CPU.

## Outcome

*(empty: to be filled in by the verifying agent)*
