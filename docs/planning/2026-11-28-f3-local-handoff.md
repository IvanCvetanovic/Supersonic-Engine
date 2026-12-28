# Local verification handoff: the trusted shader build path (F3), 28 November 2026

**Read this first if you are the agent asked to run the first shader sitting on the owner's PC.**
It says what F3 is, what the cloud session has and has not checked, and what to run, in order, with the result each step
should give. It is the same kind of document as [2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md); read that
one's Rules and the surprises recorded in [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md)
once (Smart App Control, `pwsh`, a `bash` on `PATH` that is the WSL launcher, absolute paths, `build-lv` not git-ignored): they
will happen again.

The work is the Wave 0 card [F3](2026-11-27-plan/cards/F3.md) of the [detailed plan](2026-11-27-detailed-plan.md), the part that
needs the PC: "the pinned SDK, the first recorded run of the shader step on Windows, the lock's rows". The code to verify is on
`lane/b` in three commits, **`9c3d157`** (the table, the pin, the tool, the guard, `test_shaderlock`), **`dca37ee`** (`tools/check.sh`,
the pre-push hook, CI, the scratch compiler and the paired-render script) and **`9d61d95`** (the docs, the ledger entry, the
handoffs and the tracker row; no new tool or script code beyond two small fixes to `tools/ShaderTool.cmake` and `tools/shader_equivalence.py`,
plus one comment in `src/platform/ExecutablePath.hpp`), and then a review pass over them, **`9639dce` and `ae6fce3`**, which changes the tool,
the test and `tools/check.sh` (what it found and fixed is in the card's as-built note). Check out the tip of whatever branch carries them (the tool,
the table and the scripts are as the review pass leaves them). Nothing has been pushed to `main`, no tag exists, no game has moved its pin, and no pull request
is open. **No GLSL and no `.spv` changed in these commits**, and nothing here asks you to change one unless step P4 finds a blob
that does not reproduce.

Like the other records in this directory it is a dated snapshot: do not edit the sections above [Outcome](#outcome) to match
what you find. Append to Outcome, on a new branch, `local-verification-f3`, and not to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an assertion, skip a
   suite, or edit the lock, a blob, a digest or a pin to get green. The one edit this document expects is the lock's rows
   written by the tool (step P6), and the pin's text only where step P1 says so, in its own commit. A failure at P3 or P4
   is the most important thing you can report; stop at anything you cannot explain.
2. **The expectation of every step is written down before it runs.** A result that differs is reported as it is.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`, no `Co-Authored-By` or
   session trailers. Do not push to `main`, do not tag, do not bump a game's pin, do not edit a game repository.
4. **Git Bash, not the WSL `bash`.** Every `bash tools/...` below is run from Git Bash at the engine root
   (`C:\Program Files\Git\bin\bash.exe`); `tools/check.sh` runs the shaders step through the `bash` that is running it, and
   `tools/shaders.sh` through the `cmake` on `PATH` (override: `CMAKE=<path to cmake.exe> bash tools/shaders.sh ...`).
5. **Exit codes:** `bash tools/shaders.sh <command>` exits 0 ok, 1 stale or a job that differs, 2 blob drift, 3 usage or an
   environment that cannot answer. Print it with `echo "exit=$?"` right after, and record it.
6. **Record the machine** at the top of your Outcome for each laptop: OS build, CPU, GPU and driver, `git --version` and
   `git config core.autocrlf`, every `cmake` on the machine with its version (the one on `PATH`, and Visual Studio's bundled one:
   4.3.1 on the 11 November record), the Vulkan SDK version, **every line of `glslc --version`**, `spirv-val --version`.

## What F3 is

Before F3 the shader blobs were reproducible only by hearsay: CI pins SDK 1.4.357.0 in five places and nothing in the code names
it; `tools/check.sh shaders` in the cloud passed with a stale blob (no `glslc` means it skipped the recompile and returned 0);
the games never build the engine's `Shaders` target and ship the committed `.spv`, so a stale or foreign blob reaches players
unseen; and both games built a workaround against a compiler that is not the one that made the blobs. F3 adds, without touching a
blob:

- **`cmake/ShaderJobs.cmake`**: the 18 jobs, one table (`tools/shaders.sh jobs` prints it; `CMakeLists.txt`, `tools/check.sh`,
  the pre-push hook and CI read it).
- **`assets/shaders/compiler.pin`**: `sdk 1.4.357.0` and `shaderc v2026.3`. The second line is **the one thing nobody has seen
  run**: it is what the 11 November record calls the PC's `glslc`, and a compiler is "the pin" when the first line of its
  `--version` starts with `shaderc v2026.3` followed by a space or the end of the line.
- **`assets/shaders/shaders.lock`**: a placeholder, a header and no rows, which the tool reads as "no lock yet". Step P6 writes
  its rows; until then `tools/shaders.sh status` cannot tell a stale blob from a clean one, and the `Shaders` target's guard
  is off.
- **`tools/ShaderTool.cmake` and `tools/shaders.sh`**: `jobs`, `digests`, `status`, `plan`, `verify`, `build`, `lock`, `scratch`,
  `consistency` (the header of the `.cmake` file and `AGENTS.md`, "Shaders", say what each does). A `cmake -P` script cannot exit
  with a chosen status, so the tool prints `shadertool-exit: <code> <word>` last and the wrapper turns it into the exit status.
- **A guard on the `Shaders` target**: with the lock populated, a compiler that is not the pin writes into
  `<build>/shader-scratch/` and not into `assets/shaders`, and CMake says so (`-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` restores the
  old behaviour).
- **`tools/check.sh shaders`** now checks the table against the disk, the blobs against the lock, and, when it finds the PINNED
  `glslc`, recompiles every job and ends `N of N identical`; a `glslc` that is not the pin fails with "not the pin"
  (`--any-compiler` asks for a look). **`tools/check.sh docs`** now fails when `compiler.pin` and CI's SDK version differ, or a
  populated lock does not have one row per job.
- **`test_shaderlock`**, a `cmake -P` ctest entry (not a suite; the suite count does not move), and
  `docs/handoffs/shaders/TEMPLATE.md`, the protocol every later wave's shader batch follows.
- **`tools/shader-equivalence.sh`**, which belongs to the cloud: scratch blobs against committed blobs, by picture.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, CMake 3.28.3, Mesa lavapipe under Xvfb, `JOBS=2`, no `glslc`:

- **`test_shaderlock` fails before the change and passes after it.** On the base commit (the tool did not exist) the first run
  reported 12 failed checks and stopped in its third section on the missing `cmake/ShaderJobs.cmake`. After the review pass: **282 checks, 0
  failures** (the first version had 204; 186 and a `SKIPPED:` line for the compiler legs when run by hand without the stand-in `glslc`, which
  ctest lists as Skipped; 284 on a tree whose lock has its rows, because the committed lock is read once more). The same script passes
  under **CMake 3.20.5** (the stated floor), **3.28.3** and **4.3.1** (the owner's PC's version), pip-installed into a scratch
  folder: nothing newer than 3.20 is used. It covers: the table is the 18 jobs the build registers and the `.spv` files on disk;
  a digest is the same for LF and CRLF copies of a source containing `;`, `[`, `]`, `\`, `${}` and non-ASCII text, and equals
  `file(SHA256)` of the canonical text written to a file; an edit to a source, an `#include`, a job's arguments, or a job added
  or removed, makes exactly the right jobs STALE (the seven consumers of `scene_ubo.glsl`, not the other eleven) and reverting
  makes them CLEAN; a flipped or missing blob is BLOB-DRIFT even with a pending handoff that lists every job; a pending handoff
  excuses exactly what it lists, a `built` one nothing, `Must-not-change` overrides `Stale-jobs`, STRICT excuses nothing and
  fails on any pending handoff and on a placeholder lock; CRLF copies of every GLSL source, the pin, the lock, the table, `ci.yml`
  and a handoff read the same as LF; `verify`, `build`, `lock` and `scratch` against a stand-in compiler (exactly the stale jobs
  are compiled and rewritten, the others keep their bytes **and** their modification time, a compile that fails leaves the old
  blob alone, an unpinned compiler is refused with "not the pin", `v2026.30` is not `v2026.3`, a `--version` with CRLF still
  matches); `plan` against a real git repository, with a CRLF base.
- **Mutation-checked:** 34 deliberate bugs in the tool and the pin reader, one at a time, each run against the test. 27 were
  caught outright (the digest ignoring includes or arguments, drift not compared or excused, STRICT excusing, `Must-not-change`
  ignored, a job with no row or a lock row with no job passing, `build` rewriting clean jobs or replacing a blob after a failed
  compile, the pin matched by prefix, `lock` accepting an unpinned compiler, `consistency` reading one version, `scratch` writing
  into the tree or over a blob, `plan` reading the working tree for the base, and others). Three showed a gap in the first version
  of the test (a stale job whose bytes do not change, a `version:` read across steps, a base commit with CRLF); the cases were
  added and the mutants caught on the re-run. Four are equivalent and stay uncaught: CMake's `file(READ)` and `execute_process`
  already turn CRLF into LF in all three versions, so removing the tool's own `REPLACE` of CRLF changes nothing (it stays for a
  CMake that does not).
- **The guard, through a real configure:** with a stand-in compiler and a populated lock, the pin writes into `assets/shaders`,
  another version writes into `<build>/shader-scratch/` with the message, and `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` writes into
  `assets/shaders` again. With the placeholder lock the guard is off and says so.
- **`tools/check.sh docs`:** before the change it passed with one of CI's five SDK versions edited (`1.4.358.0`, exit 0);
  after, it fails naming the step (exit 1). It also passes on the tree that contains the new docs and the placeholder lock.
  **`tools/check.sh shaders`** in the cloud now says what it ran (the table against the disk, the lock) and what it did not (the
  recompile: no `glslc`).
- **Scratch against committed, by picture** (`tools/shader-equivalence.sh`, lavapipe under Xvfb, the tool's scratch compiler
  `tools/glslc_shim.py` over libshaderc 2023.8, whose bytes are not the committed ones):
  All eleven fixtures of `tests/fixtures/fixtures.json` (AllPasses at 40 frames and MainScene at 120, 1280x720; the nine
  others at 640x360), each rendered twice with the committed blobs and twice with scratch blobs of the same sources:
  **11 of 11 IDENTICAL**, 0 pixels differ, and every side reproduces itself. The 11 committed-blob md5s equal the ones F13
  recorded for this device (`tests/fixtures/baseline/`; AllPasses `d1901bbf...`, MainScene `5ed6f146...`), which says the
  script's packaged-game runs are F13's. The negative control, a `shader.frag` with its colour channels swapped, reads DIFFERENT
  on AllPasses (554,744 of 921,600 pixels, largest channel difference 92/255) and on MainScene (551,011, 86/255). The
  differential (`--base-ref 7e72729`, two scratch builds by the same compiler) of AllPasses and `cutout`: IDENTICAL. **The first
  run on all eleven read nine DIFFERENT**, which was the script's fault and not the compiler's: the scratch run folder had no
  `tests/`, so the engine said "No scene file at tests/fixtures/..." and drew its built-in scene (exit 0, one md5, `8464405a...`,
  for every fixture inspected). The script now links `tests/` and fails on that line, and the numbers above are from the fixed
  script. NEAR was not needed: lavapipe reproduced the picture exactly, so the tolerance (0.5 percent, 1/255) is still a guess
  with no measurement behind it. This says nothing about another GPU, about GLSL that is edited, or about the pin.
- Every target builds with no warning (Release, WERROR) and all 74 ctest entries pass (72 suites, `test_reporttext`,
  `test_shaderlock`); `git status -- assets/shaders` after every build and every run listed here showed nothing.

**Not checked, and so your list:** the pin's text (nothing has run the pinned `glslc` here), whether the 18 blobs reproduce
under it (**`frag_compact.spv` is the one blob that has never had a recorded byte comparison against the pinned compiler**: the
commit that added it recorded `spirv-val` only), the whole tool on Windows under Git Bash, under Visual Studio's CMake 4.3.1 and
under the 3.29.2 on `PATH`, `test_shaderlock` on Windows (the `create_symlink` fallback to a copy, `git` on `PATH`, `.exe`
paths), `check.sh shaders` on Windows (`cygpath`, the SDK's `PATH` entry, and `tools/shaders.sh`, which it runs and which uses `mktemp`, `awk`, `sed` and `tail`: Git Bash has them, and nothing has run them there), the second laptop, and pictures on either GPU.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `glslc --version`, first line | starts `shaderc v2026.3`, then a space or the end | the 11 November record: "shaderc v2026.3, SDK 1.4.357.0" |
| `bash tools/shaders.sh jobs \| wc -l` | 18 | the table |
| `bash tools/shaders.sh status` before P6 | exit 0, word `no-lock` | the placeholder |
| `test_shaderlock` through ctest | `Passed`, **282 checks, 0 failures** (284 once the lock has rows) | the cloud's count; a group the machine cannot run (no symlinks, no `git`) makes it `Skipped`, which is not a pass |
| `test_shaderlock` run by hand, no stand-in | `SKIPPED: test_shaderlock: 186 checks, 0 failures, 1 group(s) NOT RUN` | the cloud's count |
| `bash tools/check.sh shaders` with the pinned `glslc` | `18 of 18 identical`, exit 0, `frag_compact.spv` among them | 17 of 17 on 11 November, byte for byte, with `core.autocrlf=true`; the 18th has no record |
| `spirv-val --target-env vulkan1.0` on each blob | no output | commit 6048936's message says it ran |
| `bash tools/shaders.sh lock` | 18 rows, header `# compiler:` (the version text, one line each) and `# sdk: 1.4.357.0` | the tool |
| `bash tools/shaders.sh status --strict` after P6 | exit 0, `clean` | |
| a blob with one byte flipped | `status` exit 2 `blob-drift`, `check.sh shaders` fails; `build` rewrites it and `git status -- assets/shaders` is then empty | |
| a comment added to `scene_ubo.glsl` | `status` exit 1 with exactly `vert.spv frag.spv frag_compact.spv world_shape_vert.spv grid_vert.spv sky_vert.spv sky_frag.spv` STALE; `build` then says `UNCHANGED` for all seven and `git status -- assets/shaders` is empty | commit 6048936 added 11 lines to `shader.frag` and its diff stat lists no change to `frag.spv` |

## The checklist

Do P0 to P2 first: if the pin's text or the tool does not run, nothing after them can be read.

### P0. The machine, and the compiler

Git Bash at the engine root, on a new branch `local-verification-f3` from the commit under test.

```bash
git switch -c local-verification-f3
git --version; git config core.autocrlf
cmake --version | head -1
"/c/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" --version | head -1
export PATH='/c/VulkanSDK/1.4.357.0/Bin:'$PATH
glslc --version          # record every line
spirv-val --version
```

**Expect** `core.autocrlf` `true`, two CMakes (3.29.2 on `PATH`, 4.3.1 bundled; the paths are the 11 November record's, correct
them if they moved), and a `glslc` whose first line starts `shaderc v2026.3`. Record all of it.

### P1. The pin's text

Compare the first line of `glslc --version` with `assets/shaders/compiler.pin`'s `shaderc` line.

**Expect** the pin matches. This step is the manual comparison of that first line with the pin's: `bash tools/shaders.sh status` runs no
compiler and names none. The first command that checks it for you is P4's, which prints `compiler: <path>: <first line> (the pin: shaderc
v2026.3, SDK 1.4.357.0)` (a compiler that is not the pin is refused there, with the words "not the pin"). **If it does not match**,
the pin's text is wrong and the guard and `verify` would call the right compiler foreign: edit only the `shaderc` line of
`assets/shaders/compiler.pin` to what the first line says after the word `shaderc` (up to the first space, if there is one),
commit it alone (`F3: the compiler pin's text, as the pinned glslc prints it`), and record the first line verbatim. A wrong
`sdk` line is a different finding: CI installs 1.4.357.0 and `bash tools/check.sh docs` holds the two together.

### P2. The tool on Windows, under both CMakes

```bash
for c in cmake "/c/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"; do
  echo "== $c"
  CMAKE="$c" bash tools/shaders.sh jobs | wc -l;            echo "exit=${PIPESTATUS[0]}"
  CMAKE="$c" bash tools/shaders.sh status;                 echo "exit=$?"
  CMAKE="$c" bash tools/shaders.sh consistency;            echo "exit=$?"
done
```

**Expect**, for each CMake: `18`, exit 0; `status` exit 0 with `no lock yet` and `shadertool-exit: 0 no-lock`; `consistency` exit 0 with
`ci.yml: 5 Install Vulkan SDK steps, each at SDK version 1.4.357.0, the pin's`. **A CMake 4 policy warning, a CRLF problem or a
different count is the finding this step exists to find** (the tool has only run under 3.20.5, 3.28.3 and 4.3.1 on Linux).

### P3. `test_shaderlock` on Windows

```bash
cmake -DENGINE_DIR="$(pwd -W)" -DWORK="$(pwd -W)/build-lb-f3/shaderlock" -P tests/shaderlock/run_shaderlock_test.cmake
```

(`$(pwd -W)` is the Windows form of the path; use a scratch folder that is not under `assets/`.) **Expect** the last line
`SKIPPED: test_shaderlock: 186 checks, 0 failures, 1 group(s) NOT RUN (see above)` (the stand-in is not given, so the compiler legs are
not run; it also refuses a `-DWORK` that is or holds the checkout, so a wrong scratch folder fails at once and removes nothing). Then, in a configured build tree
(`cmake --build build --config Release --target shaderlock_fake_glslc`; `ctest --test-dir build -C Release -R test_shaderlock -V`)
**expect** `Passed` and `282 checks, 0 failures`. Whatever differs, record the first `FAIL:` line and its detail verbatim.
Likely suspects, from reading: a `create_symlink` that Windows refuses without developer mode (the tool falls back to copying;
the three scratch cases that need a symlink then say NOT RUN and ctest lists the test `Skipped` with `SKIPPED:` as its last line:
record that and turn developer mode on for a full run), `git` not on the `PATH` the test sees (the `plan` group says NOT RUN), a
path with a space, and `shaderlock_fake_glslc` failing to compile under MSVC with `SUPERSONIC_WERROR=ON` (its environment reads are
`_dupenv_s` on Windows for that reason, and nothing here has compiled that branch: a C4996 or C4244 is a finding).

### P4. The baseline: 18 of 18

```bash
bash tools/check.sh shaders; echo "exit=$?"
```

**Expect** exit 0, the line `Every shader source is compiled by a job, and every job's blob is on disk and no other.`, then
`status` saying `no lock yet`, then `compiler: ...glslc.exe: shaderc v2026.3 ... (the pin: ...)` and 18 lines
`IDENTICAL  <blob>`, **including `frag_compact.spv`**, and `verify: 18 of 18 identical`. This is the first recorded run of the
shaders step under Git Bash (`cygpath` and the SDK's `PATH` entry are unverified, and so is the wrapper the step runs, `tools/shaders.sh`:
it calls `mktemp`, `awk`, `sed` and `tail`. `tools/check.sh` itself no longer calls `mktemp`, which is all that sentence used to mean.)
`git status` afterwards is empty. **If a blob is DIFFERENT**: stop, record which and the two sizes, and do not lock. The card's
default is to regenerate it in its own commit with its own ledger entry (`bash tools/shaders.sh build --all`, then
`git diff --stat -- assets/shaders`, which must list only that blob), because the pinned compiler is the authority; that is the
owner's decision to confirm, since it changes the bytes a phone GPU runs for the compact scene set (Magic Portals sets
`compactSceneForOldGpus`). Do not lock over a blob that does not reproduce.

### P5. `spirv-val`

```bash
for f in assets/shaders/*.spv; do spirv-val --target-env vulkan1.0 "$f" >/dev/null || echo "FAIL $f"; done; echo done
```

**Expect** no `FAIL` line. A blob that needs a newer target environment is a finding: record the environment it passes under.

### P6. Write the lock

```bash
bash tools/shaders.sh lock;                       echo "exit=$?"
bash tools/shaders.sh status;                     echo "exit=$?"
bash tools/shaders.sh consistency;                echo "exit=$?"
# set `Status: confirmed` in docs/handoffs/shaders/2026-11-28-f3-bootstrap.md, then:
bash tools/shaders.sh status --strict;            echo "exit=$?"
bash tools/check.sh docs;                         echo "exit=$?"
git status --short; git ls-files --eol assets/shaders/shaders.lock
```

**Expect** `lock` exit 0 and `lock: wrote 18 rows`; `status` exit 0 `clean` with 18 CLEAN; `consistency` exit 0 (`the lock has the
18 jobs' rows, in order`); `status --strict` exit 0; `check.sh docs` passes (the lock's rows now equal the table); `git status`
lists exactly `assets/shaders/shaders.lock` and the bootstrap handoff (and `compiler.pin` only if P1 changed it, in its own
earlier commit); `git ls-files --eol` says `i/lf w/lf` for the lock (the `.gitattributes` row; the PC checks GLSL out with CRLF
and the lock with LF). Commit those two files, as the owner: `F3: the first lock, written under the pinned compiler (SDK 1.4.357.0)`.

### P6b. The guard on the `Shaders` target, through a real configure

The lock has rows now, so the guard is live. A configure only (nothing here builds the engine), three times. The build folders are
under `build-lb-f3/`; `git status --short -- assets/shaders` must stay empty throughout.

```bash
export PATH='/c/VulkanSDK/1.4.357.0/Bin:'$PATH
G="-DSUPERSONIC_BUILD_EDITOR=OFF -DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF -DSUPERSONIC_BUILD_TESTS=OFF"
cmake -S . -B build-lb-f3/guard-pin     -DGLSL_COMPILER=C:/VulkanSDK/1.4.357.0/Bin/glslc.exe $G 2>&1 | grep -i "shader compiler"
cmake -S . -B build-lb-f3/guard-glslang -DGLSL_COMPILER=C:/VulkanSDK/1.4.357.0/Bin/glslangValidator.exe $G 2>&1 | grep -i "shader compiler"
cmake -S . -B build-lb-f3/guard-source  -DGLSL_COMPILER=C:/VulkanSDK/1.4.357.0/Bin/glslangValidator.exe -DSUPERSONIC_SHADERS_INTO_SOURCE=ON $G 2>&1 | grep -i "shader compiler"
cmake --build build-lb-f3/guard-pin --target Shaders; echo "exit=$?"; git status --short -- assets/shaders
cmake --build build-lb-f3/guard-glslang --target Shaders; echo "exit=$?"; git status --short -- assets/shaders
```

**Expect** two lines each. `guard-pin`: `-- Shader compiler: C:/VulkanSDK/1.4.357.0/Bin/glslc.exe`, then `-- Shader compiler guard: on; the compiler is
the pin (shaderc v2026.3, SDK 1.4.357.0), so blobs are written into assets/shaders`. `guard-glslang`: the same first line with
`glslangValidator.exe`, then `guard: on; the compiler is NOT the pin (glslangValidator makes different bytes from glslc for the same
source). The Shaders target writes into build-lb-f3/guard-glslang/shader-scratch, not assets/shaders ...`. `guard-source`: `... NOT the
pin (...); SUPERSONIC_SHADERS_INTO_SOURCE=ON, so its bytes go into assets/shaders anyway`. **Never build `guard-source`**: that is the
configuration that rewrites the committed blobs with another compiler's bytes. The first build (`guard-pin`) exits 0 and `git status`
is empty after it (the pinned compiler reproduces the committed bytes, which is P4 again by another road); the second (`guard-glslang`)
exits 0 or reports which shader glslangValidator cannot compile (record that, it is not an F3 finding) and, whichever it does,
`git status` is empty after it and `build-lb-f3/guard-glslang/shader-scratch/` holds what it made. A `git status` that lists a blob
after either build is the finding this whole feature exists to prevent: stop and report it.

### P7. The negative controls

Each is undone before the next. (a) A byte flipped in a blob:

```bash
cp assets/shaders/sky_vert.spv /tmp/sky_vert.good
printf '\xff' | dd of=assets/shaders/sky_vert.spv bs=1 seek=100 count=1 conv=notrunc 2>/dev/null
bash tools/shaders.sh status; echo "exit=$?"
bash tools/check.sh shaders;  echo "exit=$?"
bash tools/shaders.sh build;  echo "exit=$?"
git status --short -- assets/shaders
```

**Expect** `status` exit 2, `BLOB-DRIFT  sky_vert.spv`; `check.sh shaders` exit non-zero; `build` exit 0 with `REWROTE sky_vert.spv`
and nothing else rewritten; `git status` then empty (the pinned compiler restored the committed bytes). (b) A comment in the shared
block:

```bash
echo '// negative control' >> assets/shaders/scene_ubo.glsl
bash tools/shaders.sh status; echo "exit=$?"
bash tools/shaders.sh build;  echo "exit=$?"
git status --short -- assets/shaders
git checkout -- assets/shaders/scene_ubo.glsl; bash tools/shaders.sh status; echo "exit=$?"
```

**Expect** `status` exit 1 with exactly these seven STALE and the other eleven CLEAN: `vert.spv frag.spv frag_compact.spv
world_shape_vert.spv grid_vert.spv sky_vert.spv sky_frag.spv`; `build` exit 0 with seven `UNCHANGED  ... (compiled; the bytes are the
committed ones)` lines and no `REWROTE` (a comment cannot change a blob, as commit 6048936's diff stat showed for `frag.spv`);
`git status` empty; after the checkout `status` exit 0. **A `REWROTE` here is a finding**: the pinned compiler makes different
bytes from a comment (debug info, a source hash?), which would make every comment edit a blob change. (c) Line endings:

```bash
git ls-files --eol assets/shaders/compiler.pin assets/shaders/shaders.lock assets/shaders/shader.frag docs/handoffs/shaders/TEMPLATE.md
bash tools/shaders.sh status; echo "exit=$?"
```

**Expect** `i/lf w/lf` for the pin, the lock and the template, `i/lf w/crlf` for `shader.frag` (with `core.autocrlf=true`), and
`status` exit 0 `clean`: a lock written from a CRLF working tree is the one a LF checkout (the cloud's) reads as clean.

### P8. The squash onto a moved main, once

The protocol's riskiest step is landing a wave's branch after `main` moved with other GLSL edits. Walk it in a throwaway
worktree and never push it:

```bash
git worktree add ../engine-f3-walk HEAD && cd ../engine-f3-walk && git switch -c main-walk
git switch -c shaders/wave-f3-walk
echo '// batch' >> assets/shaders/scene_ubo.glsl
cp docs/handoffs/shaders/TEMPLATE.md docs/handoffs/shaders/2026-11-28-wave-f3-walk.md
bash tools/shaders.sh plan --base main-walk            # three lines; put them in the copy's header, set Stale-jobs from the output
bash tools/shaders.sh plan --base main-walk --handoff docs/handoffs/shaders/2026-11-28-wave-f3-walk.md; echo "exit=$?"
git add -A; git -c user.name=walk -c user.email=walk@example.com commit -qm batch
git switch main-walk; echo '// main moved' >> assets/shaders/bloom_blur.frag; git -c user.name=walk -c user.email=walk@example.com commit -qam moved
git switch shaders/wave-f3-walk; git -c user.name=walk -c user.email=walk@example.com merge -q --no-edit main-walk
bash tools/shaders.sh plan --base main-walk --handoff docs/handoffs/shaders/2026-11-28-wave-f3-walk.md; echo "exit=$?"
git switch main-walk; git merge --squash shaders/wave-f3-walk >/dev/null; git -c user.name=walk -c user.email=walk@example.com commit -qm squash
bash tools/shaders.sh status --strict; echo "exit=$?"
cd .. && git worktree remove --force engine-f3-walk
```

**Expect:** the first `plan --handoff` exit 0 (`the handoff's three lists are the ones the tree gives`); after the merge
the second exits 1 (`the handoff is stale`: main's edit to `bloom_blur.frag` makes `bloom_blur.spv` stale against the lock, and
the handoff's `Stale-jobs:` does not list it, while `May-change:` and `Must-not-change:` are unchanged because main already has
that edit); and `status --strict` on the squashed main exits 1 (`stale`, the seven consumers of `scene_ubo.glsl` and
`bloom_blur.spv`, and a pending handoff), the failure that step 10 of the template's PC procedure exists to catch before a push.

### P9. The second laptop (RTX 3060)

Install SDK 1.4.357.0 if it can be (otherwise write `byte reproduction not checked on this laptop`), then on the committed
result: P0, P2, P3 and P4. **Expect** the same lines as the first laptop **except where the lock now has its rows**: P2's `status` is exit 0
`clean` with 18 CLEAN (not `no lock yet`) and `consistency` says `the lock has the 18 jobs' rows, in order`; P3 counts 284 checks with
the stand-in (the `NOT RUN` run by hand counts 188); P4's `status` line is the 18 CLEAN. A different CMake is not a finding, a different count is.
Write its environment block (OS build, CPU, GPU, driver, compiler, CMake, SDK): the RTX laptop's are not written down anywhere yet.

### P10. Report

On `local-verification-f3`: append to Outcome, per step, what ran and the exit codes, surprises first, with every
`glslc --version` line, the 18 lines of P4, the count lines of P3, and any `FAIL:`. Then tell the owner which of these is true:
the pin's text held or was corrected (P1); 18 of 18 reproduced or which did not (P4); the lock's rows are committed (P6).
Only then does the cloud's compiler-free `status` mean something; the tracker row stays "in review" until this Outcome is read.

## Outcome

Empty until the run. Append here, on a new branch, `local-verification-f3`.

### 28 December 2026: the first sitting, run on Linux, not on Windows

**Read first.**
- This was the owner's Linux PC, not the Windows PC this document describes. Every Windows-only check is **NOT CHECKED**:
  Git Bash, MSVC, both Windows CMakes, `cygpath`, `core.autocrlf=true` (CRLF sources), and `shaderlock_fake_glslc` under MSVC.
- The compiler is the pinned one: LunarG's Linux SDK 1.4.357.0 tarball (sha256 `0f09bf6a0625e346bf004be70b92907e934a4c76606b323441b2baf3a5a0e66d`,
  equal to LunarG's published value), unpacked into a user folder. The system's `glslc` 2026.1 compiled nothing here.
- **The pin's text holds. 18 of 18 blobs reproduce byte for byte, `frag_compact.spv` among them. The lock's 18 rows are committed.**
- The code is `08e75646` (the branch tip), not the f3 tree `ae6fce3`: the lock has to describe the GLSL that the batches start from.

**Machine.** Ubuntu 26.04, Linux 7.0.0-56, AMD Ryzen 9 9950X3D2, AMD Radeon AI PRO R9700 (RADV GFX1201) and the CPU's Raphael iGPU,
Mesa 26.2.4, git 2.53.0 (`core.autocrlf` unset), CMake 4.2.3, GCC 15.2.0.
`glslc --version`: `shaderc v2026.3 v2026.3` / `spirv-tools v2026.3 v2022.4-1283-gb707790a` / `glslang 11.1.0-1493-g168d452a` /
empty line / `Target: SPIR-V 1.0`. `spirv-val`: `SPIRV-Tools v2026.3 v2026.3.rc1-1-g9a49b088`.

| Step | Result |
|---|---|
| P1 | The first line starts `shaderc v2026.3 `. The pin is unchanged. |
| P2 | 18 jobs; `status` exit 0 `no-lock`; `consistency` exit 0. It counts **6** SDK install steps in `ci.yml` (expected 5), all at 1.4.357.0. |
| P3 | By hand: `SKIPPED: test_shaderlock: 186 checks, 0 failures, 1 group(s) NOT RUN`. With the stand-in, after the lock: **284 checks, 0 failures**. |
| P4 | `check.sh shaders` exit 0, `verify: 18 of 18 identical`. |
| P5 | `spirv-val --target-env vulkan1.0`: no `FAIL`. |
| P6 | `lock: wrote 18 rows`; `status` exit 0 clean, 18 CLEAN; `consistency` exit 0; `check.sh docs` exit 0; the lock is `i/lf w/lf`. `status --strict` exits **1**, not 0: `2026-12-25-wave-6-1.md` is pending, a batch written after this document. |
| P6b | The guard says what is expected in all three configurations. Both `Shaders` builds exit 0, `git status -- assets/shaders` empty, 18 files in `shader-scratch`. `guard-source` was never built. |
| P7a | `status` exit 2 `BLOB-DRIFT sky_vert.spv`; `check.sh shaders` exit 1; `build` says `REWROTE sky_vert.spv` only; `git status` then empty. |
| P7b | Seven jobs read **COVERED** (stale, listed by the pending W6-1 handoff) instead of STALE, so `status` exits 0, not 1. They are the seven expected. `build`: seven `UNCHANGED`, no `REWROTE`. |
| P7c | Pin, lock and template `i/lf w/lf`; `shader.frag` is `w/lf` here (no `autocrlf`), so the CRLF leg is NOT CHECKED. |
| P8 | As expected: first `plan --handoff` exit 0, after the merge exit 1 `stale-handoff`, after the squash `status --strict` exit 1. |
| P9 | Second laptop: not run. |

### Added 28 December 2026, after the merge: expected results above that no longer hold

For P9 (the second laptop, not run yet) and any later run of this document on the merged branch. The sections above stay as
written.

- P2 and every `consistency`: `ci.yml` has **6** `Install Vulkan SDK` steps, not 5 (S33 added one).
- P2 and P4: `status` lists 18 CLEAN, not `no lock yet`, and names `pending handoffs: 2026-12-25-wave-6-1.md`.
- P3: by hand **188** checks, not 186; through ctest **284**, not 282.
- P6 is not run again: the lock is written. `status --strict` exits **1** while a handoff is pending.
- P7b, while wave 6-1 is pending: the seven jobs read COVERED, not STALE, and `status` exits **0**, not 1.
- The branch: `local-verification-f3` on origin is the Linux PC's. A later run is appended on a new branch,
  `local-verification-f3-windows`.
