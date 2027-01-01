# Shader handoff: wave <n>, <date>

<!-- Copy to docs/handoffs/shaders/<date>-wave-<n>.md on the branch shaders/wave-<n> and fill every field. The header is
everything above the first "## " heading, one `Key: value` per line: tools/ShaderTool.cmake reads Status, Stale-jobs,
May-change and Must-not-change from it (any punctuation between the .spv names is fine), and `tools/shaders.sh plan
--base <ref> --handoff <this file>` says whether the three lists are still the ones the tree gives. This file is not a
handoff and is never read as one. -->

Status: pending
Branch: shaders/wave-<n>
Base: <the commit the first shader edit started from>
Head: <the commit this file was last regenerated at>
Stale-jobs: <output names from `bash tools/shaders.sh plan --base <Base>`>
May-change: <output names from the same command>
Must-not-change: <output names from the same command>

## What this is

The cloud writes GLSL, C++, tests, UPGRADING entries and this file on the branch above and NEVER a `.spv`: blobs are
made on the owner's PC by the pinned compiler (`assets/shaders/compiler.pin`; today SDK 1.4.357.0, `shaderc v2026.3`).
The branch lands as ONE squash commit carrying source, blobs, lock, this file and the UPGRADING entries.

`Status:` is `pending` until the PC has built and locked the batch, then `built` (the PC's commit), then `confirmed`
(after a cloud session has re-rendered the batch's fixtures with the committed blobs and appended `scratch trust: N of N`
to the Outcome), or `abandoned`. While it is `pending`, `tools/shaders.sh status` excuses exactly the jobs under
`Stale-jobs:` (minus any under `Must-not-change:`); `status --strict`, the merge gate, excuses nothing and fails on a
pending handoff. `BLOB-DRIFT` (a blob whose bytes are not the lock's while its input is) is never excused.

## The batch

| Item | UPGRADING entry | Jobs it makes stale |
|---|---|---|
| <card id> | <entry title> (the branch and this file in the hash slot: a squash replaces the branch's commits) | <outputs> |

## What the cloud checked, and with what

- Fixtures rendered on lavapipe before and after, with the scratch compiler (`bash tools/shader-equivalence.sh`), md5 each,
  **PROVISIONAL** because a scratch compiler made them: <fixture, before, after>
- Validation layers and synchronization validation on those renders (`bash tools/check.sh validation`): <result>
- `bash tools/shaders.sh status`: <result>

## What the cloud could not do

<The blobs. Anything that needs a real GPU, MSVC or eyes.>

## What the owner's PC runs

Git Bash at the engine root, the SDK first on PATH. Each step has its expected result written BEFORE it runs; a different
result is a finding, never something to explain away. Record every output in the Outcome.

0. `export PATH='/c/VulkanSDK/1.4.357.0/Bin:'$PATH; glslc --version`. **Expect** a first line that starts `shaderc v2026.3`
   and is followed by a space or the end of the line. Record every line.
1. SYNC: `git fetch origin; git switch shaders/wave-<n>; git merge origin/develop`, then
   `bash tools/shaders.sh plan --base origin/develop --handoff docs/handoffs/shaders/<this file>.md`. **Expect** exit 0 and
   `the handoff's three lists are the ones the tree gives`. Exit 1 says develop moved and this handoff is stale: stop, and the
   cloud regenerates it.
2. `git switch --detach origin/develop; bash tools/check.sh shaders`. **Expect** `18 of 18 identical` (or the count of the
   jobs then) and exit 0. It proves the compiler and the base; if it fails, stop.
3. `git switch shaders/wave-<n>; bash tools/shaders.sh status`. **Expect** exit 0 `covered`: the stale jobs are exactly
   `Stale-jobs:` and no job is `BLOB-DRIFT`.
4. `bash tools/shaders.sh build; git diff --stat -- assets/shaders`. **Expect** only `May-change:` blobs in the diff. A
   `Must-not-change:` blob in it stops the batch: the pinned compiler disagrees with the claim that the edit did not touch it.
5. `bash tools/check.sh shaders`, then `spirv-val --target-env vulkan1.0 <blob>` on every blob in the diff. **Expect** exit 0
   and no output from `spirv-val`.
6. `bash tools/shaders.sh lock`; set `Status: built`; `bash tools/shaders.sh status --strict`. **Expect** `lock` to write one
   row per job and `status --strict` to say `clean`, exit 0.
7. `cmake --build build --config Release --target SupersonicEngine`, then the device runs of the batch's fixtures: hidden,
   fixed step, with validation and with synchronization validation on; md5 of each picture recorded; one screenshot kept for
   eyes. Record the GPU and the driver.
8. Commit the blobs, the lock and the Outcome on the branch.
9. LAND: on develop, `git pull`, `git merge --squash origin/shaders/wave-<n>`, one commit carrying source, blobs, lock, this
   file and the UPGRADING entries.
10. BEFORE PUSHING develop: `bash tools/shaders.sh status --strict` and `bash tools/check.sh shaders` again on develop as it now
    stands. A squash onto a branch that moved is exactly where a stale lock slips in. **Expect** both to pass.

The second laptop (RTX 3060): the same SDK version if it can be installed (otherwise say `byte reproduction not checked`),
steps 0 and 2 on the committed result, then step 7 on its GPU.

## Outcome

<Appended by the owner's PC (and by the cloud's `scratch trust: N of N` after the landing). Empty until then.>
