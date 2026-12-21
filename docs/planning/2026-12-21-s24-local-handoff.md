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

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Append your results to the Outcome at the foot, on a branch (`local-verification-s24`),
and do not edit the sections above it.

## What S24 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one S24 entry. In short: **additive, nothing existing changed what it does.** A game that calls none of it sees no difference; the engine registers no
contributor, so no recording, checkpoint or corpus trace moved (nothing in the tick calls any of it). The new calls are made from a game's own layer or script, never by the engine.

- `NavGrid::FindPath(start, goal, buffers)`: an A* whose cost is exactly `DistanceAt(start)` after `Build({goal})`, with counts (`expanded`, `generated`) that pin its tie-breaks.
- `LineOfSight`, `Smooth`, `NavBounds::CellCenters`, `NavSystem::FindRoute`: the path turned into a few waypoints that never cross dearer ground than what they replace.
- `NavStampOptions`, the defaulted fourth parameter of `StampColliders`: a three-argument call stamps what it always did (20 cells, hash `1641865468111848095`, read from the base commit's own code).
- `NavSystem::Publish` and `RegisterContributor`: a game's grid folded into the state hash, so a replay notices a wall written on another tick.
- **No ABI minor was taken** (14.16, `SupersonicScriptContext` 208 bytes): no script can reach any of it, by the card's own decision.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after; the other pins, the bench's four checksums
and the corpus are as they were. **New numbers to compare on your machines (they are the point of V2):** the paths of 240 seeded searches, `0xb5d74b8daa6d3242` over the integers and
`0x158cb161a9a4d2b1` over the waypoints' float bits (pinned in `test_determinism`, and reproduced by the independent Python reference `docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py`).

## What the cloud checked, and how far that goes

GCC 13.3, glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, as root; the full gate list with its results is in the card's As built and the tracker row. Evidence is in
`/home/user/w5-evidence/S24/` on the cloud box and is not in git. **Clang 18.1.3 builds every changed target without a warning and its three suites print GCC's counts and the same two
path hashes.** The mutation pass and the sweep are in [2026-12-21-s24-mutants/README.md](2026-12-21-s24-mutants/README.md).

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **MSVC**: that `NavGrid.cpp`, `NavSystem.cpp` and the three suites compile and pass | Only GCC and Clang were run here. The code is integer arithmetic on `int64_t` and `uint64_t`, a `std::map` and `std::vector`, and nothing platform specific | V1 |
| **A second CPU** (the PC's and a laptop's: AMD and Intel): that the two pinned path hashes are the same | One CPU model here. The search, the sight, the price and the smoothing are integers end to end, and `SupersonicCore` compiles with FP contraction off, so the float hash (waypoints from `NavBounds::CellCenters`) is the one that could differ, which is why it is kept apart from the integer one | V2 |
| **How `DrawPath` LOOKS** in a real window | Lavapipe renders lines, but nothing in the engine draws a route (a game calls `DrawPath`); the tests count the lines and check where each vertex is. A person looks | V4 (optional) |
| **Penumbra's and Magic Portals' own suites** against this engine | Neither repository is on the cloud box. Additive, so none should move | V5 |
| **A sanitizer run** | Not this lane's job: the orchestrator's `tools/check.sh asan` and `tsan` (no thread was added) | the orchestrator |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `test_nav` | `test_nav: 428 checks, 0 failures` on every compiler | nothing in it depends on the machine; a lower count means a block of cases fell out of `main()` |
| `test_determinism` | `test_determinism: 626 checks, 0 failures`; the line `[S24] pinned paths: 240 searches, 217 found, 204 shortened by smoothing, 3152 cells folded` | the two pinned hashes are CHECKED, so a moved one fails a named check |
| `test_replay` | `test_replay: 3390 checks, 0 failures` | one S24 case adds 292 to the 3098 of the base |
| the whole `ctest` | the same entries as the Wave 4 tip, every one passing (`test_hotreload` Skipped as root and `test_inputmap` Skipped without a comma locale are as before); S24 adds no suite | the three suites above are extended, not added |
| `python3 docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py hashes` | `integer path hash  b5d74b8daa6d3242` and `waypoint float hash 158cb161a9a4d2b1` | the reference is a second implementation in Python (`selfcheck` compares its A* with a plain Dijkstra and must print `astar vs dijkstra disagreements: 0`) |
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

Expect `626 checks, 0 failures` and, from the Python, both hashes as above. If the INTEGER hash differs on one machine, the search broke a tie differently (the ordered buckets are meant to
make that impossible); stop, that is the most important finding there is. If only the FLOAT hash differs, a compiler contracted a multiply-add in `NavBounds::CellCenters` (the build is
meant to forbid it); say which compiler and flags. Also run `SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay` on one of them (Git Bash, a display): every pin unmoved.

### V3: Timing, recorded and never asserted

`test_nav` prints `[S24] FindPath, 1024 x 1024 open, corner to corner: N ms, 1024 expanded of 1048576 cells (recorded, not asserted)`. The cloud box measured 6.5 to 6.9 ms. Write each machine's
number in the Outcome. A search that expands more than 1,024 cells there is a failure of the suite and not a timing.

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

## Outcome

*(empty: to be filled in by the verifying agent)*
