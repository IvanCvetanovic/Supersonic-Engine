#!/usr/bin/env bash
# The statement-deletion sweeps of X4's review pass (20 December 2026): every single-line statement of the code whose bits a hash or a recording depends on (the hash's terms, the
# additive scene list and its loader), of the review pass's own fixes (the job system's owner filter and handles, the Prepare bookkeeping, the texture registry's prewarm, the glTF
# extraction) is deleted in turn in the scratch worktree, the suites that can see it are rebuilt and run, and the file is restored. Lines are the hunks of `git diff -U0 <SWEEP_BASE>`
# where a range is not given: 8583321 (the Wave 4 round 1 tip) for the code steps 1 to 5 added, 4b32229 (the end of the first pass) for the code of the review pass alone.
# SceneManager.cpp is swept over Prepare, IsPrepared, measure and Progress (the lines the review pass changed), not over every line X4 added to it.
#
# usage: docs/planning/2026-12-19-x4-mutants/tools/run_sweeps_review.sh <scratch worktree> <output dir>
#
# This is the order the pass ran them in, including the second tiers: a sweep is run, its survivors are read, each one gets a test or an argument, and the survivors a test was written
# for are run again (SWEEP_ONLY=<lines>) against the tests as they stand. The files of results/ named sweep-*.tsv are the outputs, the first runs and the re-runs side by side.
# SWEEP_SUITE_LIMIT is how many seconds one suite may run before a hang counts as a kill (the job system's suites take seconds; sweep.py's default is 120).
set -u
WT="${1:?scratch worktree}"; OUT="${2:?output dir}"
HERE="$(cd "$(dirname "$0")" && pwd)"
export SWEEP_BASE=8583321
export SWEEP_SUITE_LIMIT="${SWEEP_SUITE_LIMIT:-40}"
mkdir -p "$OUT"
# sweep <file> <first> <last> <suites> <tag>   (0 0 = the lines the base does not have)
sweep() { python3 "$HERE/sweep.py" "$WT" "$OUT" "$1" "$2" "$3" "$4" "$5" > "$OUT/sweep-$5.tsv" 2> "$OUT/sweep-$5.err"; }
SIX=test_sceneload,test_replay,test_scenemanager,test_serialize

# First tier, steps 1 and 2 and the review pass's changes to them.
sweep src/core/StateHash.cpp       0 0     test_sceneload,test_replay                                   statehash
sweep src/core/SceneMembership.cpp 0 0     test_sceneload,test_replay                                   scenemembership
sweep src/core/SceneSerializer.cpp 0 0     $SIX                                                         sceneserializer
sweep src/core/SceneManager.cpp    103 232 test_sceneload,test_assetprefetch,test_scenemanager          scenemanager
sweep src/core/JobSystem.cpp       0 0     test_jobs                                                    jobsystem

# Second tier: the survivors a test was written for (SceneMembership 47, SceneSerializer 906 907 944 958 962, SceneManager 222, JobSystem 180 190 194), against the tests as they stand.
SWEEP_ONLY=47,72                        sweep src/core/SceneMembership.cpp 0 0     test_sceneload,test_replay    scenemembership-rerun
SWEEP_ONLY=869,906,907,944,958,962      sweep src/core/SceneSerializer.cpp 0 0     $SIX                          sceneserializer-rerun
SWEEP_ONLY=907                          sweep src/core/SceneSerializer.cpp 0 0     $SIX                          sceneserializer-rerun2
SWEEP_ONLY=222                          sweep src/core/SceneManager.cpp    103 232 test_sceneload,test_assetprefetch,test_scenemanager  scenemanager-rerun
SWEEP_ONLY=180,190,194                  sweep src/core/JobSystem.cpp       0 0     test_jobs                     jobsystem-rerun

# The review pass's own code in the two files it added statements to after the first pass (base 4b32229). A device suite runs under xvfb-run with SUPERSONIC_REQUIRE_DEVICE=1 (sweep.py does).
SWEEP_BASE=4b32229 sweep src/core/GltfLoader.cpp            0 0 test_gltf,test_assetprefetch  gltfloader
SWEEP_BASE=4b32229 sweep src/renderer/TextureRegistry.cpp   0 0 test_device                   textureregistry
echo done > "$OUT/sweeps.done"
