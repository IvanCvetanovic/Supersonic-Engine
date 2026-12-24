# Local verification handoff: checkpoint saves (S20R), 24 December 2026

**For the agent asked to verify S20R on the owner's PC and laptops.** The work is [card S20R](2026-11-27-plan/cards/S20R.md) (its As built says where the code differs from the card), step 5 of card S20, on branch `cloud/b3`.
The cloud box is Linux x64, GCC 13.3 and Clang 18: every result below is from there. **Nothing has run under MSVC.** The rules of the earlier handoffs apply unchanged: a failing check is a finding and never a value to
re-pin; run each executable once; record each machine's OS, CPU, compiler and SDK.

## What the cloud ran

- `test_checkpoint` (961 checks): a slot written in `SnapshotMode::Runtime` mid-run resumes bit for bit (the same state hash at every tick, the same scene and runtime block at the end), with a Gameplay control beside
  every case that must differ; `test_savegame`, `test_serialize`, `test_replay`, `test_scenemanager`, `test_sceneload`, `test_simdriver`; fifteen planted faults ([2026-12-24-s20r-mutants](2026-12-24-s20r-mutants/README.md)).
- The GCC 13.3 and Clang 18 builds wrote byte-identical slots for the two carried worlds, and each resumed the other's with 0 of 61 hashes differing (recorded, not promised).
- The default is unchanged: the queue's Gameplay slot (W4.181) is md5 `a66cb434b551d5f217c49fa7f0c45a78`, 1314 bytes, restored hash `0c4791ef5ea25171`, as before; `test_checkpoint` pins the envelope text made before
  the mode existed.
- On the final tip: the full ctest (107 of 107; `test_json`, `test_inputmap`, `test_savegame` and `test_hotreload` report Skipped there for want of a comma locale or because the box runs as root), `tools/check.sh` `docs`, `replay`, `headless`, `corpus`, `bench`, `frames`, `options` and `mingw`, all green, and a Clang 18 build of the touched suites. No sanitizer build in this lane.

## What to run

| # | Where | Command or action | Expect |
|---|---|---|---|
| K1 | PC, MSVC | Build the tip with `-DSUPERSONIC_WERROR=ON`; `test_checkpoint` in Release and in Debug | 0 failures. A differing hash is a finding about floating point or container order (the contact tracker's walk order first): record the case and the first differing tick |
| K2 | PC and a laptop | On one machine `$env:SUPERSONIC_CHECKPOINT_SLOT="write:<folder>"; test_checkpoint`; carry the folder; on the other `check:<folder>` (unset the variable afterwards) | Two lines, `[Checkpoint] measured: N of 61 hashes differ` and `components`. Information only: the promise is the same build |
| K3 | owner | Read ARCHITECTURE.md "The checkpoint mode (S20R)" and decide whether a game adopts it | A yes per game, with the state it must register (a runtime contributor for each `StateHash` contributor, `RegisterStorage` for a storage whose order it reads), or no |

## Not done, and why

- Nothing has run under MSVC (the contact tracker's set order is implementation behaviour; the one-shot walk list and the bucket counts are tested on libstdc++ only).
- No game uses it: neither game's sources are on the cloud box.
- A new context object holding simulation state is not caught by the guards (the storage rules are checked against every component in the headers, the context is not).

## Outcome

(to be written by the agent that runs this)
