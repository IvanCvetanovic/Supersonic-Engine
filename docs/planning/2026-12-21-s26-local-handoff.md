# Local verification handoff: Networking, round 1 (S26, steps 1 and 2 and the two-peers question), 21 December 2026

**Read this first if you are the agent asked to verify S26 round 1 on the owner's PC and laptops.**
It says what round 1 changed, what the cloud session has and has not checked, and what to run, in order, with the result each step should give written down *before* the run. It is a document of the
same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list).
Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; run each executable once (Smart App Control); record each machine's
OS, CPU, compiler and CMake versions; report on a branch, not `main`.

The work is [card S26](2026-11-27-plan/cards/S26.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 5 lane C, branch `wave5/c`, from `7073b2c`. **Round 1 builds no socket, no thread and
no clock**: it is the tick's input provider, the wire's bit stream, datagram and packet, a loopback network on a virtual clock, and a host guard that now allows two peers in one process. Nothing
here needs a GPU, a window, a pad or an audio device, so **no step below needs the laptops' graphics**: the only reason to run anything locally is MSVC, a Debug build with checked containers, a second CPU
architecture, and the two games.

| Commit | What |
|---|---|
| `594a8fe` | the card (all three rounds) |
| `1fb0a42` | step 2: `core/net` (bit stream, transport, loopback, per-tick packet) and the new suite `test_netwire` |
| `fb3d567` | step 1: `TickInputProvider` (live, recording, replaying, queued) and `RecordingSession::{SetInputProvider, InputKind}` |
| `41652fc` | the guard: a second `SimulationHost` with the same input bindings is allowed; docs and the UPGRADING entry |
| `346386e` | the mutation pass's tests and patches (`docs/planning/2026-12-21-s26-mutants/`) and the floors they moved |
| the closing commit that carries this file | the card's As built, the tracker row and this file |

Nothing has been pushed to a game, no game has moved its pin and no pull request is open. Append your results to the Outcome at the foot, on a branch (`local-verification-s26`), and do not edit the
sections above it.

## What round 1 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one S26 entry. In short:

- **Nothing a game calls changed and no pinned value moved.** `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo` and the other recorded pins (the cloud ran all fifteen pin sets with both
  corrupted-checkpoint controls) record what they recorded, the simulation corpus (K1 to K22, 29 lines) is identical to the Wave 1 base on `trace`, `recording.replay` and `exit`, and the tick's twenty steps are the same text.
- **One thing a game could notice:** `SimulationHost` (and so `RunHeadless`) no longer throws for a second live host in a process when it asks for the same input bindings (same `InputMap`, game flag and
  title) as the first; it throws only for other bindings, with a sentence that says "other input bindings". A game that relied on the second host being refused will not be refused.
- **New, additive:** `core/TickInputProvider.hpp`, `RecordingSession::SetInputProvider`/`InputKind`, `core/net/*`.
- **Known limits of two peers in one process, measured and documented, not repaired:** the `Application` quit latch is the process's, and the plugin's scripts belong to the host that LOADED the plugin
  (`ScriptRegistry` is the process's): that host destroyed first takes them from a peer, while a peer, or a host that was refused or failed, takes nothing (the review pass changed `HotReloadEngine::unload`
  and the host constructor for that). A tick a provider refuses has already latched the frame's pending edges and clicks (measured, not repaired). Peers that must outlive the loading host are processes (round 3).
- **Added by the review pass (same day, all in UPGRADING's one entry):** the queue is bounded by a window of 1,024 ticks above the run and the window follows the run; `SetUp` to record or replay is refused on a
  session that was handed a provider; the two decoders answer `TooShort` for a null buffer that claims bytes; the packet's seal is a checksum and not authentication.

**Numbers to compare on your machines (suite check counts, not pins):** `test_netwire` 361028, `test_replay` 3643, `test_simdriver` 4111 with no sample plugin beside the binary and 4149 with it, `test_scripts` 240 with no plugin and 394 with it. A different
count on MSVC is a finding: a lower one means a block of cases fell out.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, as root. The logs are on the cloud box in `/home/user/w5-evidence/S26/` and are not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0 and no warning, at the closing commit (the full build was 133 steps at `41652fc`; the closing commits changed tests and documents only) |
| `ctest --test-dir build-check/release` with `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 102 entries, all passed or Skipped: `test_json`, `test_inputmap`, `test_savegame` (no locale with a comma for a decimal point) and `test_hotreload` (as root) |
| `tools/check.sh docs` | exit 0 |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: fifteen pin sets reproduce, every corrupted-checkpoint control fails at its tick, the stall and the seed probes' controls fail where they must |
| the corpus compare against the Wave 1 base | `trace`, `recording.replay` and `exit` identical on 29 of 29 lines (70 files), and this build's two runs byte for byte equal |
| `tools/check.sh headless`, and `tools/check.sh options` | both exit 0: the four legs (the pins through `SupersonicHeadless`, two processes beside one plugin over 309 polls, the exit-code table with its controls, the link check with every control held), and the options-off tree, which reproduces `MainScene`'s pin, with the subproject leg and its controls |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, the touched targets and suites | `test_netwire`, `test_replay`, `test_simdriver`, `GameScripts` and `SupersonicHeadless` build with no warning; the suites report `361028`, `3643` and `4149` checks and no failure, GCC's counts exactly (`test_scripts` 394 and `test_hotreload` 116 as well; measured on the cloud box at the review pass) |
| the mutation pass and the statement sweep | [the mutants' README](2026-12-21-s26-mutants/README.md): 89 mutants, 86 killed and 3 argued equivalent; 239 statements, 121 killed, 107 that do not build, 11 argued |

## What the cloud could not implement or test

| What | Why not | Step |
|---|---|---|
| **MSVC** (any configuration), and a **Debug** build with the CRT's asserts and the checked STL | Nothing was built with MSVC here. The new code indexes vectors and maps and `BitReader` reads a caller's bytes through a pointer; a checked build would abort on a mis-index that a Release build reads as garbage | L1 |
| **A second CPU architecture** (arm64 laptop or phone) for the wire's bytes | `test_netwire` pins the bytes of a hand-worked bit stream (`bdca2a00`), a sealed packet (`11230502aabb0001014a482ee6`) and the CRC of `123456789` (`CBF43926`); they are written to be the same on every machine (no `memcpy` of an integer) and only x64 has run them. A big-endian machine does not exist in the fleet | L2 |
| **Two peers in one process on Windows** | The host guard's mutex, the `Application` quit latch and the plugin registry were measured on Linux only; the plugin case needs `GameScripts` beside the test binary (built with the plugin on) | L3 |
| **The two games' suites against this engine**, and a search of each for a second `SimulationHost` or a caught `std::logic_error` | Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be) are not on the cloud box and may not be edited | L4 |
| **Clang or GCC older than the ones used**, libc++ | Only GCC 13.3 and Clang 18.1.3 | L1 |
| **ASan, UBSan and TSan over the new code** | Not built here (the orchestrator's gate, and the disk); the new code is written to have none: no signed overflow, no shift by 64, no out-of-bounds read, and the mutants that remove a bound crash the suite | the orchestrator's `tools/check.sh asan` |
| **Real sockets, a wall clock, `ws2_32` and loss on a real link** | Round 3 | none yet |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 102 entries pass; `test_hotreload` RUNS for a user who cannot write into the plugin folder; the others as on the cloud | one suite more than before (`test_netwire`) |
| `test_netwire`, `test_replay`, `test_simdriver` last lines | `361028 checks, 0 failures`, `3643 checks, 0 failures`, `4149 checks, 0 failures` (4111 with no `GameScripts` beside the binary, and then exit 77 Skipped, which is how it says so) | no case depends on the machine |
| `MainScene` replay pins | `0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0` | the provider moved statements and nothing a run computes |
| the corpus against a base recorded on that machine | every line identical on `trace`, `recording.replay` and `exit` | same |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### L1: Build and every suite, MSVC (once), Debug and Release

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 102 entries passing in each configuration, with the Skipped ones named above or none. Then the three suites by themselves, once each, in Debug, and
write their last lines down:

```
build\Debug\tests\test_netwire.exe
build\Debug\tests\test_replay.exe
build\Debug\tests\test_simdriver.exe
```

Expect `361028`, `3643` and `4149` (or `4111` and Skipped with no plugin beside it). **A Debug run matters:** the CRT's asserts and the checked STL are on, `BitReader` reads through a raw pointer with a
bit count, and `QueuedInputProvider` erases a range of a map; an abort is a finding with the file and line.

### L2: The wire's bytes on a second architecture (any arm64 machine, once)

```
build/tests/test_netwire
```

Expect `361028 checks, 0 failures`. The bytes it pins are `bdca2a00` (a hand-worked bit stream), `11230502aabb000101` sealed as `11230502aabb0001014a482ee6`, and `CBF43926` for the CRC-32 of `123456789`
(`86999792` with the default protocol id): if one differs on that machine and not on x64, the code reads a word in host order somewhere, which it was written not to do. Stop and report it.

### L3: Two peers in one process on Windows

```
build\Release\tests\test_simdriver.exe
```

Expect the section "PEERS: TWO HOSTS IN ONE PROCESS" to pass: two hosts of MainScene each fed its own input, alternating frames, each hash trail equal to the same host run alone over 120 ticks, and the swapped
control different. Expect the four plugin cases (they need `GameScripts.dll` beside the executable) to pass too: a peer destroyed first leaves the survivor's trail equal to its solo one, a refused or failed host beside a
live one takes nothing, and the host that loaded the plugin destroyed first leaves the survivor's trail DIFFERENT from its solo one, because that is the measured limit. Also expect the case that presses D
between frames to pass (no key reaches a host's tick) and the one that measures what a refused tick has latched. If the peers' trails differ from the solo trails on Windows, that is the most important finding of this file: option B of the card (two hosts, one `Input`) does not hold there.

### L4: The two games (read, and run their suites against this engine)

```
git grep -n "SimulationHost\|RunHeadless" -- "*.cpp" "*.hpp"
git grep -n "logic_error" -- "*.cpp" "*.hpp"
```

Run in each game's repository. Expect no second host built in one process and no catch of `std::logic_error` that depends on the old refusal. Then build each game against this engine (the pin move is the
game's own change, on its own branch) and run its suites; expect nothing to move, because nothing a game calls changed. Record which suites moved, if any.

## Round 2 (steps 3 and 4: the bad link, the clock and the lockstep session), 22 December 2026

Added below round 1's checklist; nothing above this line was edited. Same rules, same branch (`wave5/c`, from `5aacf2c` for round 2: round 1 and its review pass), and the same promise: no socket, no thread and no clock of the machine's own. The
session reads a `NetTimeSource`, and every test hands it a `VirtualTime`; the first wall-clock source is round 3's, in the one file allowed to read a clock.

| Commit | What |
|---|---|
| `4517262` | the card's round 2 |
| `9b418f3` | step 3: `LinkSimulator`, the presets and their pinned hashes, `link_model.py` (the Python model that gives the same seven hashes), the new suite `test_netlink` |
| `9b9e31c` | step 4: `NetClock`, `SyncPacket`, `LockstepSession` and the proof that a run never advances without every player's input; `test_netwire`'s floor 361028 to 361044 |
| `46d0d59` | the cases the mutation pass and the sweep asked for (`test_netlink` 3785 to 4818 checks) |
| `3f840f9` | the mutation pass (88 mutants) and the statement sweep (418 statements): [the round 2 README](2026-12-21-s26-mutants/README-round2.md) |
| `91c0ed7` | the review pass: a real headless host through six stall histories (`test_simdriver`), and H1 and H3 written down as the limits of lockstep |
| `861d1cc` | the review pass: a sync stamp that is not a time cannot pin the echo; a doubled sync keeps its first arrival; the sync interval's edge; the proof's clocks six hours apart; the headers' and comments' corrections |
| `629507d` | the review pass: the proof with no outside pump on the links, a run that begins at tick 5000, a reorder chance with no delay counted, the no-clock scan reads fifteen files |
| `345ab20` | the review pass: a window over the path's MTU is lost whole (measured, documented) |
| `b7319f3`, `e6945b2`, `f902b27` | the review pass: a `Send` that drops a datagram does not pump (the mutant that lived), the 48-line reference file, the ten mutants ([README-review.md](2026-12-21-s26-mutants/README-review.md)) |
| the commit that carries the review pass's documents | the card's review and fix pass, UPGRADING, README, ARCHITECTURE, the tracker row and this block |
| the closing commit that carries this block | the card's As built, UPGRADING's entry, README, ARCHITECTURE, the tracker row, the reference measurement file and this block |

### What round 2 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one more S26 entry ("S26, round 2"). In short: **additive** (four new modules in `core/net`, one new suite, `test_netwire`'s floor); nothing calls them, the tick is the same twenty steps, and **no pinned value moved**. The new pins
are the seven presets' delivered-stream hashes and the sync packet's golden bytes. The script ABI stays 14.16 and no game suite is affected.

### What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, as root; Clang 18.1.3 for the touched suites. The logs are on the cloud box in `/home/user/w5-evidence/S26/r2/` and are not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (112 steps after the new files) |
| `ctest --test-dir build-check/release` with `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 103 entries, 0 failed: `test_json`, `test_inputmap`, `test_savegame` (no locale with a comma) and `test_hotreload` (as root) Skipped |
| `tools/check.sh docs` | exit 0 |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: fifteen pin sets reproduce as recorded, every corrupted-checkpoint control fails at its tick, the stall, hold and seed probes hold |
| the corpus compare against the Wave 1 base | `trace`, `recording.replay` and `exit` identical on 29 of 29 lines (70 files), and this build's two runs byte for byte equal |
| `tools/check.sh headless`, and `tools/check.sh options` | both exit 0 (the four legs, the two-process leg over 264 polls with no stray file, the link check with every control held; the options-off tree) |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, every target of its tree | builds with no warning; `test_netlink` 4913 (4818 at the closing commit) and `test_netwire` 361044 checks, no failure, GCC's counts exactly, and the 48 `[netlink]` measurement lines (34 at the closing commit, the review pass added 14) byte for byte GCC's; `test_simdriver` 4224 with the plugin, as GCC's |
| the mutation pass and the statement sweep | [README-round2.md](2026-12-21-s26-mutants/README-round2.md): 88 mutants, 85 killed and 3 argued equivalent; 418 statements, 320 killed, 86 that do not build, 12 argued |

### What the cloud could not test

| What | Why not | Step |
|---|---|---|
| **MSVC** (Debug with the CRT's asserts and the checked STL, and Release) over `test_netlink` | Nothing was built with MSVC here. `LockstepSession` indexes a ring by `tick % 256` and a deque by a tick difference, the decoders read a caller's bytes by a pointer and a size, and `LinkSimulator` keeps a sorted container: a checked build aborts on a mis-index that a Release build reads as garbage | L5 |
| **The seven preset hashes and the proof's measurements on a second compiler, a second CPU architecture and a second standard library** (MSVC, arm64, libc++) | They are integers by design (SplitMix64, `%`, no `std::uniform_*`, no float in the link), and equal on GCC and Clang and to a Python model written apart. The pacer in the proof does use one float, `TickPacer`'s accumulator, which a compiler that fuses multiply-add (arm64 GCC by default) could round differently | L6 |
| **The two games** | Not on the cloud box; neither includes `core/net/` (read, not run) | L7 |
| **ASan, UBSan, TSan over the new code** | The orchestrator's gate (disk); the new code is single-threaded, has no signed overflow (the clock's sums are of numbers under 2^60) and no shift by 64 | the orchestrator's `tools/check.sh asan` |
| **A real socket, a wall clock and real loss** | Round 3 | none yet |

### The expectations for round 2, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 103 entries pass; the Skips as named above (and `test_hotreload` RUNS for a user who cannot write into the plugin folder) | one suite more than round 1's 102 |
| `test_netlink` last line | `test_netlink: 4913 checks, 0 failures`, in Debug and in Release | nothing in it depends on the machine: a virtual clock, its own generator, integers |
| `test_netwire` last line | `test_netwire: 361044 checks, 0 failures` | its no-clock scan reads the eight new files |
| the seven preset hashes (`testEachPresetsDeliveredStreamIsPinned`) | pass: `e1dab7c44bb690aa`, `e95d8492cf244ae3`, `a0b21035a5b6107f`, `15fc9d1ad03fd18b`, `2eed02b6960e1fe1`, `55fb3c8add308448`, `1a9a2ee7425b5f04` | integer arithmetic; equal on GCC, Clang and the Python model |
| the 48 `[netlink]` lines | byte for byte [the reference file](2026-12-21-s26-netlink-lines.txt) | the same inputs and the same arithmetic; the stall figures and the dropped seconds are the proof's measurements |
| every replay pin and the corpus | what they were | the tick, the hash and the replay format are untouched |

### L5: `test_netlink` on MSVC, Debug and Release (the build of L1 does it; this says what to read)

```
cmake --build build --config Debug --target test_netlink test_netwire
cmake --build build --config Release --target test_netlink test_netwire
build\Debug\tests\test_netlink.exe
build\Debug\tests\test_netwire.exe
build\Release\tests\test_netlink.exe
build\Release\tests\test_netwire.exe
```

Git Bash is the same with forward slashes. Expect `test_netlink: 4913 checks, 0 failures` and `test_netwire: 361044 checks, 0 failures` in each. The Debug run takes longer than the 0.2 seconds of the cloud's Release (the proof runs
every preset to 600 ticks and the sweeps over seeds are loops of thousands of datagrams); the suite has a 300 second timeout under ctest. **A failure here is a finding:** read the file and line. In Debug an abort with "vector subscript out of range" or
"deque iterator" names a mis-index in `LockstepSession`'s rings or `LinkSimulator`'s held list that Release hides. A single `testEachPresetsDeliveredStreamIsPinned` failure with every other case green means the generator or an integer conversion
differs on that machine: stop and report which preset, and never move a value.

### L6: The measurements on a second architecture, compiler and standard library (any arm64 machine, once; MSVC counts as a second compiler)

```
build/tests/test_netlink | grep '^\[netlink\]' | tr -d '\r' | diff - docs/planning/2026-12-21-s26-netlink-lines.txt && echo SAME
```

PowerShell:

```
build\Release\tests\test_netlink.exe | Select-String -Pattern '^\[netlink\]' | ForEach-Object { $_.Line } | Set-Content -Encoding ascii netlink-lines-mine.txt
git diff --no-index --ignore-cr-at-eol --stat docs/planning/2026-12-21-s26-netlink-lines.txt netlink-lines-mine.txt
```

Expect `SAME` (Git Bash) or no output (PowerShell). The seven hashes already passed in L5 if their case did; this file is the stronger comparison: it holds every player's stalled frames, their longest stall, the frames a provider refused, the ticks written off and what
the link dropped, duplicated and reordered, for every preset, for machines at other rates and clocks apart, for three players and for the two controls. A line that differs while every case passed is a MEASUREMENT difference, and the cause is one of two, which the
line names: (1) the link's counts (`link dropped`, `duplicated`, `reordered`) differ: the generator or an integer conversion is not the same there, which is also a finding for the seven hashes; (2) only the pacer's figures (`dropped N s`, `up to N ticks a frame`, a stalled-frame count at
a boundary) differ with the link's counts equal: `TickPacer`'s one float, which a compiler that fuses multiply-add can round differently. Neither is a value to move; paste both lines.

### L7: The two games (read)

```
git grep -n "NetClock\|LinkSimulator\|LockstepSession\|SyncPacket\|LinkProfile" -- "*.cpp" "*.hpp"
```

Run in each game's repository. Expect nothing: round 2 adds names under `Supersonic::Net` only, and a game with a class of the same name in that namespace is the only way it could notice. Nothing needs building.

### Round 2, review and fix pass (22 December 2026): what it changes for the local steps

Two reviews of round 2 gave sixteen findings; the card's "Review and fix pass of round 2" says each, and the commits are in the table above. What changes for the owner's machines:

- **The counts and the reference file moved** (L5, L6): `test_netlink` is 4913 checks (it was 4818), the proof prints **48** `[netlink]` lines (it was 34; the 34 are byte for byte what they were and 14 are new, from the proof's two new legs: a run that begins at tick 5000 with a real pacer, and five presets with the links pumped only by the traffic through them), and `docs/planning/2026-12-21-s26-netlink-lines.txt` holds all 48. The L6 command is unchanged and now expects the 48.
- **A new step, L8: the real driver's stall histories (`test_simdriver`).** The review found that lockstep makes a tick's input a function of the tick and not the world a function of the ticks (HU17's H1 and H3, measured here, not repaired), and `test_simdriver` now runs a headless host through six stall histories to hold it. Build and run it on MSVC, Debug and Release, **from the repository root** (the suite reads assets relative to the working directory).

  Git Bash:

```
cmake --build build --config Debug --target test_simdriver
build/Debug/tests/test_simdriver.exe | grep -E '^\[stall\]|^test_simdriver'
```

  PowerShell:

```
cmake --build build --config Debug --target test_simdriver
.\build\Debug\tests\test_simdriver.exe | Select-String -Pattern '^\[stall\]|^test_simdriver'
```

  Repeat with `Release` for `Debug`. **Expect** `test_simdriver: 4224 checks, 0 failures` (with `GameScripts` beside the binary, which the build puts there; `4186` and a `SKIPPED:` line saying four cases were NOT CHECKED without it), and one line

```
[stall] H1 driver_parented: 6 of 6 stall histories gave another trail than the unstalled run; MainScene gave none; H3: final hash differs yes
```

  **What a different result means.** The case asserts that `MainScene`'s hash at every tick is the unstalled run's, that at least one history gives `driver_parented` another trail, and that the interpolated world's hash after the last frame differs for at least one; the `6` is a measurement and any number from 1 to 6 is the same finding. If `MainScene`'s hash at some tick is NOT the unstalled run's, the case fails saying so: the plain world depends on the frame cadence on that machine, which is a finding for HU17's driver and not for S26, so stop and report the failing seed. If it fails saying H1 or H3 "was repaired", the engine changed under it: lift the paragraph in `LockstepSession.hpp` and in ARCHITECTURE.md, and say so.
- **What the cloud ran for the review pass** (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb; logs in `/home/user/w5-evidence/S26/r2review/`): a build of every target (no warning); the whole `ctest` with `SUPERSONIC_REQUIRE_DEVICE=1` and `SUPERSONIC_REQUIRE_DISPLAY=1` (103 entries, none failed; `test_json`, `test_inputmap`, `test_savegame` and `test_hotreload` Skipped for the reasons above); `tools/check.sh docs`; Clang 18.1.3 with `SUPERSONIC_WERROR=ON`, every target (120 steps, no warning), `test_netlink` 4913, `test_netwire` 361044 and `test_simdriver` 4224 with GCC's counts, and the 48 `[netlink]` lines and the `[stall]` line equal to GCC's. **Not re-run, because the pass changed nothing they read** (the only file under `src/` whose behaviour changed is `core/net/LockstepSession.cpp`, five lines, which nothing in the tick calls; no CMake file, tool or script moved): `tools/check.sh replay`, `headless`, `options`, `frames`, `speed`, `bench`, `fixtures`, the corpus compare, and the physics_bench checksums. The closing commit's results for those stand, and no pinned value moved. ASan and TSan are the orchestrator's.
- **Still the owner's, unchanged:** MSVC (L5 and now L8), a second architecture (L6, with the 48 lines), the two games (L7).

## Round 3 (steps 5 and 6: real UDP, the wall clock, a reliable channel, a handshake and the end-to-end proof), 22 December 2026

Added below round 2's checklist; nothing above this line was edited. Same rules, same branch (`wave5/c`, from `cec0b3d` for round 3: rounds 1 and 2 and their review passes). **Round 3 opens the first socket the engine has and reads
the first clock of its own**, so unlike rounds 1 and 2 this one has things only a Windows machine, a second architecture and the owner's phone can show. Nothing in it needs a GPU, a window, a pad or an audio device.

| Commit | What |
|---|---|
| `1841048` | the card's round 3 |
| `8e2663a` | step 5: `WallClockTime`, `SocketRuntime` and `UdpTransport`, the address text, the `ws2_32` link, the no-clock scan made per file; the new suite `test_netsock` |
| `6a1c325`, `1d96bf6` | step 5: `ReliablePacket`, `ReliableChannel`, `TransportDemux`; the handshake (`HandshakeHost`, `HandshakeClient`) |
| `6aa0bc6` | step 6: `tests/NetPeer.hpp` (the reference glue) and the new suite `test_netproof` |
| `ccda10d`, `6e0fc18` | step 6: `tests/net_peer_host.cpp`, `tools/verify-net-udp.sh` and the `check.sh` step `net`, with the two defects the real processes found; `LockstepSession.hpp` says what they taught |
| `b6de9f6`, `4758df1`, `01490a5`, `ce39abb` | the cases the first mutation run and the statement sweep asked for (`test_netsock`) |
| `f1b0486` | the mutation pass (62 mutants) and the sweep of the new pure code: [the round 3 README](2026-12-21-s26-mutants/README-round3.md) |
| `929b6cf` | the one thing Clang found (an unused private field in `TransportDemux`'s view), `test_netproof`'s floor and the reference lines |
| the commit after them | the documents (the card's As built, the tracker row, this block's numbers) |

### What round 3 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one more S26 entry ("S26, round 3"). In short: **additive** (new files in `core/net`, two new suites, a test-support program and a `check.sh` step); nothing calls it, the tick is the same twenty steps and **no pinned value moved**. **One new Windows
link: `ws2_32` on `SupersonicCore`**, which is why a Windows build is the first thing to run. No Android permission is added (a game that opens a socket adds `INTERNET` itself), the script ABI stays 14.16, and neither game includes `core/net/`.

### What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, as root, loopback sockets in a container; Clang 18.1.3 for the touched suites. The logs are on the cloud box in `/home/user/w5-evidence/S26/r3/` and are not in git.

| Gate | What it showed |
|---|---|
| `test_netsock` | 566820 checks with a socket on `127.0.0.1`, 566819 where the system binds an address that is not its own, 566283 with `SUPERSONIC_NETSOCK_SKIP_SOCKETS=1` or with the loopback interface down (every socket case says NOT CHECKED and the suite exits 77): the smallest is the floor (the numbers of the round's first count, before its review pass, were 566623 and 566106) |
| `test_netproof` | 15468 checks, 15131 with the real-UDP leg skipped; the same without the sample plugin beside the binary (15431 and 15098 before the review pass) |
| `test_netwire` | 361183 (its scan is per file, reads twenty-seven files of `src/core/net` and looks for twenty socket tokens; 361079 before the review pass) |
| `tools/check.sh net` | 16 seconds (18 after the review pass): two processes whose trail is the oracle's, two behind a `wifi` `LinkSimulator` that damaged datagrams, three, the negative control (first difference exactly tick 150), and the controls of the judge and of the handshake; run three times in a row clean, after the two defects it found were fixed |
| the rest | see the tracker row and the card's As built |

### What the cloud could not do

| What | Why not | Step |
|---|---|---|
| **MSVC and Winsock** (any configuration) | Nothing was built with MSVC here. `UdpTransport.cpp` has a Windows half that has never been compiled: `WSAStartup`, `ioctlsocket(FIONBIO)`, `WSAIoctl(SIO_UDP_CONNRESET)`, `closesocket`, `WSAGetLastError`, and the `SOCKET` handle held in an `int64_t` | L9 |
| **The tool script under Git Bash and PowerShell** | `tools/verify-net-udp.sh` uses `timeout`, background jobs and `wait`; there is no PowerShell version | L10 |
| **A second architecture, and a second machine** | Everything the proof pins is x64 under GCC and Clang; the world's hash has never been computed on arm64, MSVC or Apple. A lockstep game between machines of different arithmetic is NOT promised | L11 |
| **Android** | The engine adds no `INTERNET` permission; whether a game's socket opens on a phone, and whether a replay recorded on x64 reproduces on it, is the owner's | L12 |
| **A real network** | Everything here is loopback: no NAT, no firewall rule other than the one Windows may raise, no packet that crossed a router | L11 |
| **The two games** | Not on the cloud box (read, not run) | L13 |
| **ASan, UBSan, TSan** | The orchestrator's (disk). There is no thread in the new code, so TSan has nothing new to say | the orchestrator's `tools/check.sh asan` |

### The expectations for round 3, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 105 entries pass (103 suites, and `test_shaderlock` and `test_reporttext`); `test_netsock` and `test_netproof` PASS (a machine that cannot open a UDP socket on `127.0.0.1` ends them Skipped, each by its own line) | two suites more than round 2's 101 suites (103 entries then, 105 now: the count is the final engine's, recounted at integration) |
| `test_netsock`, `test_netproof`, `test_netwire` last lines | `566820`, `15468` and `361183` checks, `0 failures` (after the review pass; Windows compiles out one `test_netsock` case, the descriptor one, which makes 22 checks: 566798 there) | no case depends on the machine but the sockets and the wall clock, and those are bounded and never assert a duration |
| the oracle's pin | `9081c46be205e070` (`[netproof] oracle players=2 delay=2 ticks=300 digest=...`) | MainScene's hash trail fed the proof's inputs: x64 GCC and Clang only |
| every replay pin and the corpus | what they were | the tick, the hash and the replay format are untouched |

### L9: Build and every suite on MSVC, Debug and Release (the `ws2_32` link, Winsock)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug --target test_netsock test_netproof test_netwire net_peer_host
cmake --build build --config Release --target test_netsock test_netproof test_netwire net_peer_host
build\Debug\tests\test_netsock.exe
build\Debug\tests\test_netproof.exe
build\Release\tests\test_netsock.exe
build\Release\tests\test_netproof.exe
```

Git Bash is the same with forward slashes; run from the repository root (`test_netproof` reads `assets/scenes/MainScene.scene`). **Expect** zero warnings (`/W4 /WX`), `test_netsock: 566820 checks, 0 failures` (566798 on Windows: the case that reads descriptor numbers is POSIX only), `test_netproof: 15468 checks, 0 failures`. **What a failure means:** a link error naming
`WSAStartup` or `closesocket` is the `ws2_32` line of the root `CMakeLists.txt` not reaching the target; a `NOT CHECKED` line for a socket case means Windows would not open a UDP socket on `127.0.0.1` (a security product): say which, and note that a skipped case is not a pass.
Read three things the cloud could not: (1) `testASendToAPortNobodyHoldsIsNotAnErrorOfTheTransport` must PASS with `errors == 0` (a send to a closed port makes Windows fail the NEXT receive with `WSAECONNRESET` unless `SIO_UDP_CONNRESET` is switched off, which `UdpTransport::Open`
does: if this case fails on Windows, that call is the suspect); (2) `testASendTheSystemFailsIsCountedAndItsSentenceKept` either passes (Windows refuses a send to port 0 with `WSAEADDRNOTAVAIL`) or says NOT CHECKED; (3) whether **Windows Defender Firewall raises a prompt**
at any point of a loopback run (it should not: every bind is `127.0.0.1`). Record it either way.

### L10: Two processes over real UDP on Windows, under Git Bash (the script is bash)

```
bash tools/verify-net-udp.sh --exe build/Release/tests/net_peer_host.exe
```

**Expect** the fourteen `ok` lines the cloud printed after the review pass (`plain` ending "the oracle's trail", `lossy` ending "over wifi: N datagrams damaged" with N above 0, `three`, `control` with `first=150`, `other-protocol`, `other-world`, `nobody`, six `usage` lines and `scrub`) and the closing sentence, exit 0, in under a minute (the cloud printed seven before the review pass). A line that differs: `plain`'s `common=` is the number of ticks both printed (about 300); **`first=` in `plain`, `lossy` or `three` must be `none`: any other
value is the finding of this whole round (two peers computed different worlds on that tick), and the tick is named; keep both logs** (`VERIFY_NET_KEEP=1` keeps the scratch folder). `NOT CHECKED` with exit 77 means no UDP socket could be opened by the host. Git Bash's `timeout` and `wait` are the GNU ones;
if the script cannot start a process, say what it said. There is no PowerShell version.

### L11: A second architecture and a second machine (any arm64 machine, once; then, if the owner wants, a PC and that machine against each other)

First, alone, on the arm64 machine (any OS):

```
build/tests/test_netproof | grep '^\[netproof\]' | grep -v ' udp ' | tr -d '\r' | diff - docs/planning/2026-12-22-s26-netproof-lines.txt && echo SAME
```

**Expect** `SAME`, and the suite's own pin (`9081c46be205e070`) to pass. The `[netproof] udp` lines are wall-clock dependent (the delay the handshake measures) and are left out of the reference. A different digest with every case green is a **hash difference between x64 and this machine for the same world and the same inputs**:
that is the thing the item says is unmeasured, and the first tick that differs is the finding (run `net_peer_host` below to find it). Never a value to move.

Then, to find the tick: one process on each machine over the owner's LAN (the engine's tests never bind a non-loopback address; this one does, because the owner asked for it, and the firewall may ask): on the PC `SUPERSONIC_NET_BIND=<the PC's LAN address> SUPERSONIC_NET_ROLE=host SUPERSONIC_NET_PORT=40000 net_peer_host --scene assets/scenes/MainScene.scene --frames 300 > pc.log`,
on the other machine `SUPERSONIC_NET_BIND=<its address> SUPERSONIC_NET_ROLE=join SUPERSONIC_NET_PEER=<the PC's address>:40000 net_peer_host --scene assets/scenes/MainScene.scene --frames 300 > other.log`, then
`grep '^\[NetTick\]' pc.log > a; grep '^\[NetTick\]' other.log > b; diff a b | head`. **Expect** no difference (300 ticks) and both `[Headless] ... result=ok` lines with the same `hash=`. The first line of `diff` is the first tick whose world differs.

### L12: Android (the owner's phone)

The engine adds no `INTERNET` permission, so a game that opens a socket on a phone adds it to its own manifest (Magic Portals' packager refuses any permission today and would have to change; nothing in this repository does it). What can be checked without a socket is the item's other half: a replay recorded on x64 and replayed on
the phone, which settles arm64 for the single-player tick: record with `SupersonicHeadless --scene assets/scenes/MainScene.scene --frames 180 --record session.replay` on x64 and replay it on the phone's build with `--replay session.replay`; **expect** `Replay reproduced 180 of 180 recorded tick(s)`, and the four checkpoints of the pin
(`0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0`). A mismatch is a finding about arm64 that decides whether lockstep between a PC and a phone can ever be promised.

### L13: The two games (read)

```
git grep -n "UdpTransport\|ReliableChannel\|HandshakeHost\|HandshakeClient\|WallClockTime\|TransportDemux\|SocketRuntime" -- "*.cpp" "*.hpp"
```

Run in each game's repository. Expect nothing. Then build each game against this engine on Windows (the pin move is the game's own change) and expect it to LINK: `ws2_32` is a system library that every Windows has, so the only way it fails is a toolchain without the Windows SDK. Run their suites; expect nothing to move.

### Round 3, review and fix pass (22 December 2026)

Two reviews of round 3 gave seventeen distinct findings, all real; the card's "Round 3, review and fix pass" lists them and what was fixed (the commits are `4c97d8d` to `07e2841`, after `081585c`). Nothing the tick, the hash or the replay format reads was touched, so every pin above is what it was. What the pass adds for the owner's machines:

| What | Expected on your machine | Why |
|---|---|---|
| `test_netsock` last line | `566820` checks (Windows: `566798`, the descriptor case is POSIX only), `0 failures` | the pass added cases (a held early message, a stranger's first message, the Start's window at 31 and 32, a failed open); the floor is 566283, the count where every socket case says NOT CHECKED |
| `test_netproof` last line | `15468`, `0 failures`, and nine `[netproof-link]` lines | every run is now held to have been carried and damaged by its link |
| `test_netwire` last line | `361183` | the no-socket scan knows twenty socket tokens |
| `tools/verify-net-udp.sh` | fourteen `ok` lines and the closing sentence; the `plain` line ends "the oracle's trail" | see L14 |

### L14: The oracle through real processes, on the machines that have not computed MainScene's hash yet (MSVC, arm64, Apple)

*Added 28 December 2026: since this was written, CI's MSVC Debug build of 27 December (`bded123`) computed the oracle and `MainScene`'s checkpoints in one process (`test_netproof`, `test_simdriver`). arm64 and Apple have not, and the two-process script has not run under MSVC.*

The plain pair of the two-process script is now told an input delay of 2 and compares the host's first 300 hashes with **the oracle's digest, `9081c46be205e070`**: the number `test_netproof` pins, the hash trail of one lone host fed what two players sent. So the script is, for free, the first run of that number through two REAL processes on a machine that is not the cloud's. Run it wherever L9, L10 or L11 is run:

```
bash tools/verify-net-udp.sh --exe build/Release/tests/net_peer_host.exe
```

PowerShell form: `& "C:\Program Files\Git\bin\bash.exe" tools/verify-net-udp.sh --exe build/Release/tests/net_peer_host.exe` (from the repository root; `tools/verify-net-udp.sh` is bash, there is no PowerShell version). **Expect** the fourteen `ok` lines, the `plain` line ending "the oracle's trail", the `lossy` line ending "over wifi: N datagrams damaged" with N above 0 (it was 38 on the cloud box, and the number depends on the machine's timing: any N above 0 is right), and the closing sentence, exit 0.

**What a failure means.** `FAIL (plain) against the oracle: the first 300 hashes are not the lone host's (their digest is X, the oracle's is 9081c46be205e070)` with the two processes agreeing (`first=none`) means THIS machine's MainScene does not hash as the cloud's does: the item's unmeasured claim, and X is the number to report together with the machine, the compiler and `test_netproof`'s own `[netproof] oracle ...` line (which will say the same digest differently or the same). Never a value to move. `FAIL (plain) ... first=` with a tick is the other finding (two processes computed different worlds). `NOT CHECKED, ... exit 77` means no UDP socket could be opened or none carried a datagram to its own address; a Windows Defender prompt is worth a line. `env: invalid option -- 'u'` or similar from Git Bash or a BSD `env` means the scrub of the caller's `SUPERSONIC_NET_*` variables cannot start: say which `env`. A `FAIL (usage)` line means the program accepted a number the script says it must refuse. The cases that read descriptor numbers (`testAnOpenThatFailsLeavesNoSocketBehind`) and the loopback probe are not run by the script and the first is POSIX only: on MSVC `test_netsock` should report the same failures-free run with that case compiled out, and the loopback probe sends one datagram between two sockets of 127.0.0.1 (it must NOT say NOT CHECKED unless a security product drops loopback traffic).

Not checked here and the owner's: on Windows, whether `UdpTransport::Open(192.0.2.1, ...)` is refused with "could not bind" (`WSAEADDRNOTAVAIL`; if the system binds it, the sub-case says NOT CHECKED and exits the suite 77, which is by design); the macOS and Windows `env -u`; everything the cloud box's network namespaces stood in for (`unshare -n`: a loopback that is down, `net.ipv4.ip_nonlocal_bind=1`) has no Windows equivalent and was not tried there.

**What the cloud ran for the review pass** (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`; logs in `/home/user/w5-evidence/S26/review3/`): a build of every target (no warning), the whole `ctest` (105 entries, four Skipped by their own lines), `tools/check.sh docs`, `SUPERSONIC_REQUIRE_NET=1 tools/check.sh net` and three more runs of the script, the three net suites in the two namespaces above, 34 mutants and a 63-statement sweep, Clang 18.1.3 builds the four touched targets with no warning and reports GCC's counts, the nine `[netproof]` lines byte for byte equal and the oracle's digest through real processes equal (`build-check/clang`, the editor off). **Not run:** `replay`, `headless`, `options`, the corpus compare, `frames`, `fixtures`, `speed` and `bench` (nothing they read was edited), ASan and TSan (the orchestrator's), anything on MSVC, arm64, a phone or a real network.

## Outcome

(empty: filled in by whoever runs this)
