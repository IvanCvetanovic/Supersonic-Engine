# S20R (checkpoint saves): the planted faults

24 December 2026, on the tip of `cloud/b3`. Eight faults, each ONE textual change to one file, built in the lane's own Release tree (`-DSUPERSONIC_WERROR=ON`), run against
`test_checkpoint`, then reverted. `patches/<id>.patch` is each as `git diff`; `mutate.py <build tree> [id ...]` plants them again. All eight are killed.

| Id | File | What it breaks | Checks that failed (of 872) |
|---|---|---|---|
| m1 | core/RuntimeState.cpp | a body's sleep timer does not come back | 79 |
| m2 | core/SimulationDriver.cpp | the pacer's remainder does not come back | 6 |
| m3 | core/EventQueue.cpp | a restore announces SCENE_LOADED as any load does | 42 |
| m4 | core/SimulationDriver.cpp | the contact tracker's memory does not come back | 55 |
| m5 | core/ContactTracker.cpp | exits after a restore are walked in the rebuilt set's order | 2 |
| m6 | core/RuntimeState.cpp | the pools are not put back in order | 28 |
| m7 | core/SceneSerializer.cpp | entities come back under new handles | the suite crashes (signal 11: the driver's restored memory names handles that do not exist) |
| m8 | core/SaveGame.cpp | a Gameplay write carries the block too | 12 |

m5 survived its first run. The memory world folded the contact events into a number with a multiplier of 31 modulo 9973, and 31 has a cycle of 12 there: the twelve exits walked forwards
and backwards came to the same number. The fold is now 131 modulo 65521 (a cycle of 32,760), and the fault is killed.

What no fault here can reach: the bucket counts of the tracker's sets and the walk order on MSVC's standard library (run `test_checkpoint` there), and anything the simulation reads that a
context object holds and the block does not name.

## The review fix pass (24 December 2026)

A review found that a Runtime `Write` accepted a non-finite value the block does not carry, and that three restored values could be dropped with the suite green. The first is fixed
(`SubstitutionWatch`), the three have cases now, and seven more faults hold both (`mutate.py <build tree> m9 m10 m11 m12 m13 m14 m15`). Counts are of the 961 checks the suite has now.

| Id | File | What it breaks | Checks that failed (of 961) |
|---|---|---|---|
| m9 | core/ComponentCodec.cpp | a value `jsonSafe` replaces is not counted | 11 |
| m10 | core/FiniteNumbers.cpp | a value the number facet replaces is not counted | 7 |
| m11 | core/CameraRigCodec.cpp | a default the camera rig writer puts in is not counted | 4 |
| m12 | core/SaveGame.cpp | a Gameplay write is refused over a substitution too | 11 |
| m13 | core/RuntimeState.cpp | a world hold held by name does not come back | 3 |
| m14 | core/RuntimeState.cpp | an owed `SCENE_LOADED` is not delivered after a restore | 2 |
| m15 | core/RuntimeState.cpp | a camera rig's zoom velocity does not come back | 12 |

