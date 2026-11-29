# HU17 mutants

Each `.patch` here is one deliberate bug, made as a source edit of the HU17 commit named in its file name's stage
(`c1-` patches apply to the commit that moves the recording session, "HU17 C1: RecordingSession"), so that the owner can
replay what the card's "As built (running)" says caught it (or did not). A gate that cannot fail proves nothing, and a
mutant that no gate catches is a finding.

Replay one in a scratch worktree, never in the working tree:

```bash
git worktree add --detach /tmp/hu17-mut-c1 <the C1 commit>
cd /tmp/hu17-mut-c1
git apply /path/to/docs/planning/2026-11-29-hu17-mutants/c1-M29-no-inloop-compare.patch
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
cmake --build build --parallel 4 --target SupersonicEngine GameScripts test_replay test_simdriver sim_trace_host replay_stall_host
./build/tests/test_replay                  # the unit catchers
bash tools/verify-sim-corpus.sh compare --base <the base set> --host build/tests/sim_trace_host --once   # K lines
bash tools/verify-replay.sh --exe build/SupersonicEngine --expect-checkpoints <MainScene's four>          # the scripts
git worktree remove --force /tmp/hu17-mut-c1
```

| Patch | The bug | Card id |
|---|---|---|
| `c1-M29-no-inloop-compare.patch` | `RecordingSession::Step` never compares a checkpoint (the in-loop compare is `false &&`) | M29 |
| `c1-M30-no-first-guard.patch` | the first-divergence guard is dropped: every divergence replaces the first | M30 |
| `c1-X1-no-final-compare.patch` | `Finish` never compares the final checkpoint at the clock's tick | this stage's own |
| `c1-X2-stall-tick-dropped.patch` | `NoteStalled` sets the flag and not the tick | this stage's own |
| `c1-X3-app-stalled-reads-diverged.patch` | `SupersonicApp::ReplayStalled()` forwards `Diverged()` | this stage's own |
| `c1-X4-verdict-to-cerr.patch` | the app hands `Finish` `std::cerr`, so the verdict lines leave stdout | this stage's own |
| `c1-X5-seed-keyed-on-tick-zero.patch` | the seed is captured on every tick 0, not on the first tick recorded | this stage's own |
| `c1-X6-step-not-pinned.patch` | a replay does not pin the file's step on the clock | this stage's own |
| `c1-X7-paths-swapped.patch` | the app hands `SetUp` the record path as the replay path and the reverse | this stage's own |
