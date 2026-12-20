# X4 mutation pass (card X4, branch `wave4/e`, 19 December 2026)

What was done to the code X4 added, to find out whether the tests that came with it can fail. Nothing here is run by `ctest` or by CI: it is the record of one pass, with the tool that made it, so a later change to the same code can run it again.

One kind of mutation, in a scratch worktree (`/tmp/w4-mut-x4`, a detached checkout of `0b685f2`, the commit that ends step 5, with its own Ninja Release tree, `SUPERSONIC_WERROR=ON`, and the tests of the pass copied in; removed afterwards) and never in the working tree:

**Hand-written mutants** (`tools/mutants_x4.py`, run by `tools/run_mutants.py`, S19's harness): 79, each one edit of one place in the source, each with the reason it should matter. `patches/` holds each as a unified diff. A mutant is built, the suites that can see it are run, and it is KILLED when one of them fails (a hang over two minutes counts), SURVIVED when none does, BUILD-ERROR when `-Werror` refuses it. **Two changes to the harness:** `test_device` runs under `SUPERSONIC_REQUIRE_DEVICE=1 xvfb-run -a` with no address-space cap (lavapipe maps far more than the 3 GB the other suites run under), and a mutant lists the suites that can see it (`test_assetprefetch` and `test_sceneload` by default, with `test_device`, `test_jobs`, `test_launchoptions` and `test_simdriver` where the mutant is theirs).

**No statement-deletion sweep was run in this first pass** (the review pass of 20 December ran them: see the last section). The card asked for six to twelve mutants and 79 were written because the code is concurrent (a test that cannot fail on a dedupe, a take that does not wait or a release that counts wrongly would pass and be wrong), and the time a sweep takes (about forty minutes for ten files in S19's pass) went to the gates. **Steps 1 and 2 (the additive loader, the membership list, the hash folds, the replay lines, the asset database's lock, `JobSystem::Submit`) were not mutated in this pass at all**, and the header of `tools/mutants_x4.py` said they had been passed through the same harness by their own suites: no record of that exists, and the commit message of the pass ("79 hand-written mutants of the code of steps 1 to 5") reads as if they were. The header is corrected, the commit message cannot be, and the review pass mutated them (`tools/mutants_x4_review.py`, below).

```bash
cd docs/planning/2026-12-19-x4-mutants/tools
MUTANTS_MODULE=mutants_x4 MUTANTS_SUITE_LIMIT=120 python3 run_mutants.py <scratch worktree> <out dir> all > ../results/mutants-final.tsv
MUTANTS_MODULE=mutants_x4 MUTANTS_SUITE_LIMIT=120 python3 run_mutants.py <scratch worktree> <out dir> id1,id2   # a few again
```

The scratch tree needs `test_assetprefetch`, `test_sceneload`, `test_device`, `test_jobs`, `test_launchoptions`, `test_simdriver` and `GameScripts` built before the first mutant (the harness builds only what a mutant names, and `test_simdriver` needs the plugin beside it to run in full).

## At a glance

| Pass | Tests | Killed | Survived | Build error | File |
|---|---|---|---|---|---|
| Mutants, first run | the suites as step 5 left them (`0b685f2`) | 53 | 18 | 8 | `results/mutants-first.tsv` |
| The 26 that were not killed, again | the tests with the pass's new cases (`test_sceneload` 305, `test_assetprefetch` 203, `test_device` 194) | 20 | 5 | 1 | `results/mutants-second.tsv` |
| The two of them that were not equivalent, again (`ap-take-waited-count` after one more check on its case, `sm-prepare-colour` after its rewrite) | the final tests | 2 | 0 | 0 | `results/mutants-third.tsv` |
| **The 47 first-run kills by the three changed suites, again** | **the final tests** (`test_sceneload` 305, `test_assetprefetch` 203, `test_device` 194) | **47** | **0** | **0** | `results/mutants-fourth.tsv` |
| **The list as it stands** | | **75** | **4, argued equivalent** | **0** | `results/mutants-final.tsv` |

The six first-run kills by suites the pass did not touch (`test_simdriver` for `sd-tickscope`, `test_launchoptions` for the three `lo-` mutants, `test_jobs` for the two `js-` mutants) were not run again: those suites are as they were. A run of the whole list takes about forty minutes on the shared box.

Every new case of the pass was written for a mutant that was alive, so **its failing run is the mutant's**: the first run's row in the table below is that failure shown the other way (the suite passed with the bug in), and the final run's row is the case catching it.

**What the first run asked for.** Eighteen mutants survived and eight did not build under `-Werror` (an unused variable: rewritten with `(void)x;` forms and run again, all killed; `sm-prepare-colour`'s first rewrite was a comma in a declaration and needed parentheses). Of the eighteen, fourteen are now killed, each by a case written for it, and four are argued equivalent (below):

- `ap-decode-height`: a decoded picture is as tall as it is wide. Every fixture was square. A 4 x 2 BMP in `test_assetprefetch`'s real-decoder case.
- `ap-clear-partial`: `Clear` dropping one entry and not all of them. A case with three entries, one of them taken, requiring all three gone and two counted as released unused.
- `ap-take-waited-count`: every hit counting as one that waited. The case of a take that waited checked `waited == 1` and nothing checked that a take of a Ready entry did not wait; `waited == 0` is now in the ordinary take's check.
- `sm-progress-failed-done`, `sm-progress-failed-count`: a decode that failed is over and is counted as failed, so a loading bar fills. `test_sceneload`'s failed-decode case (two of the four decodes fail: the bar is full and `failed == 2`).
- `sm-prepare-quiet`: the rehearsal writes the asset database's counts and warnings. A case with a picture reference whose identity nothing answers to: the real load says so once, and the `Prepare` rehearsal of the same file says nothing.
- `sm-prepare-dedupe`, `sm-prepare-derived`, `sm-prepare-bulk`: the batch holds a picture two entities name once, reads the clips a sound cue names, and reads the pictures of the bulk rows. One case over a scene with all of them (five decodes, each key held).
- `sm-wait-primary`, `sm-wait-entries`: the swap and an additive load wait for the batch they were told to wait for. The tests had a door that a thread opens after 60 ms and joined that thread before looking, so a mutant that did not wait passed because the join came first; the check now reads `door.isOpen()` right after the apply call, before the join.
- `sm-keep-additive`: an additive load that is refused spends the batch, so its retry has nothing prepared. A case that has scene 0 refused and requires the batch to be there for the retry.
- `sm-endofload-new`: a New scene ages nothing out of the cache. A case in which a decode nobody claimed survives the first scene after its request and is released by the second.
- `ts-global`: the tick scope is the process's and not the thread's. The test held a scope on the thread it then read; another thread now holds one behind a latch while the main thread requires not to be inside a tick.
- `mr-forget`: a model that was reloaded keeps its stale parse in the cache (`MeshRegistry::Invalidate` must forget the key). A leg in `test_device` that requests a mesh, waits until it is Ready, invalidates it and requires the cache not to hold it.

## The four that stay alive, and why they are equivalent

- **`ap-pending-orphan`** (`if (state == Pending && handle.IsDone())` made `if (false)`). The branch exists for a job that ended without storing a verdict; the job's body catches the decoder's exceptions and always stores Ready or Failed before it returns, so with the job as written the branch is unreachable and removing it changes nothing a program can observe. (It stays in the source as a guard against a later edit of the job.)
- **`ap-decode-fail`** (`if (!decoded || width <= 0 || height <= 0)` made `if (width <= 0 || height <= 0)`). `stbi_load` leaves `width` and `height` at the 0 the function set before the call when it fails, so a null `decoded` always has a non-positive size and the second half of the condition says the same. The first half is the clearer statement of intent and costs nothing.
- **`sm-isprepared-available`** (`return progress.available && progress.known && done == total` made without `available`). Inside a tick `Progress` returns the default value, whose `known` is false, so `known` already makes `IsPrepared` false there; the one thing that differs is a warning that is logged in `Progress`, which both versions log.
- **`sm-prepare-empty`** (`if (ref.row == nullptr || ref.path.empty()) continue;` without the empty test). Every `Request*` of the cache refuses an empty path (held by `test_assetprefetch`: "no path, no request"), so an empty path that was let through is refused one call later and the batch lists nothing for it, either way.

## Every mutant

Columns: the mutant, what it does, how the first run read it, how the list reads at the end, and which suite(s) caught it in the last run that killed it. The exact text of each is in `tools/mutants_x4.py` and `patches/`.

| Mutant | What it does | First run | Final | Caught by |
|---|---|---|---|---|
| `ap-dedupe-off` | a second request of a key in flight or ready decodes it again | killed | killed | test_assetprefetch, test_sceneload |
| `ap-dedupe-ready-only` | a second request of a key still being decoded starts another decode | killed | killed | test_assetprefetch |
| `ap-failed-sticky` | a failed decode is never asked for again (a file that was not there, and is now) | killed | killed | test_assetprefetch |
| `ap-installed-sticky` | an entry already taken is never decoded again for a registry that dropped its texture | killed | killed | test_assetprefetch |
| `ap-dedupe-count` | the cache does not count the requests it shared | killed | killed | test_assetprefetch |
| `ap-take-nowait` | a take of an entry still being decoded does not wait: a miss, and the consumer decodes the same file again | killed | killed | test_assetprefetch |
| `ap-take-waited-count` | every hit counts as a wait | build-error | killed | test_assetprefetch |
| `ap-take-no-installed` | a taken entry stays Ready, so it can be taken twice | killed | killed | test_assetprefetch |
| `ap-failed-installed` | a decode that failed is Ready, so a registry would install its empty picture | build-error | killed | test_assetprefetch, test_sceneload |
| `ap-throw-ok` | a decoder that throws is a decode that worked | killed | killed | test_assetprefetch |
| `ap-disabled-take` | a cache that is off counts a miss for every take (and would hand over what a test left in it) | killed | killed | test_assetprefetch |
| `ap-disabled-request` | a cache that is off decodes what it is asked for | killed | killed | test_assetprefetch, test_sceneload |
| `ap-pending-orphan` | an entry whose job ended without a verdict stays Pending for ever (cannot happen today) | survived | survived | - |
| `ap-waitfor-nowait` | WaitFor returns at once, so a swap does not wait for the batch it was told to wait for | killed | killed | test_sceneload |
| `ap-key-srgb` | a data texture is keyed as a colour one: the registry would never find it | build-error | killed | test_assetprefetch, test_sceneload |
| `ap-gltf-ext` | a .glb is not a model to read ahead | killed | killed | test_assetprefetch, test_sceneload |
| `ap-gltf-case` | a .GLB in capitals is not a model | killed | killed | test_assetprefetch |
| `ap-decode-height` | a decoded picture is as tall as it is wide | survived | killed | test_assetprefetch |
| `ap-decode-fail` | a file stb_image cannot read is a decode that worked | survived | survived | - |
| `ap-request-empty` | an empty texture path is asked for | killed | killed | test_assetprefetch |
| `ap-epoch-early` | an entry is released one load after its request, before the load it was read for has finished | killed | killed | test_assetprefetch, test_sceneload |
| `ap-epoch-late` | an entry is kept three loads | killed | killed | test_assetprefetch, test_sceneload |
| `ap-request-epoch` | every entry is as old as the first load | killed | killed | test_assetprefetch |
| `ap-keep-noop` | Keep stamps nothing: a decode asked for before another load goes with that load | killed | killed | test_assetprefetch, test_sceneload |
| `ap-keep-future` | Keep stamps an entry as wanted by the load AFTER this one | killed | killed | test_assetprefetch, test_sceneload |
| `ap-forgetpath-noop` | a changed file leaves its stale decode in the cache | build-error | killed | test_assetprefetch |
| `ap-clear-partial` | Clear drops one entry | survived | killed | test_assetprefetch |
| `ap-released-count` | an entry that was used and is dropped counts as waste | build-error | killed | test_assetprefetch |
| `ap-order-swap` | pictures are offered before models | killed | killed | test_assetprefetch |
| `ap-offered-ignored` | an entry whose installer did not take it is offered again every frame | killed | killed | test_assetprefetch |
| `ap-count-offers` | the budget counts offers and not uploads | killed | killed | test_assetprefetch |
| `ap-budget-over` | a frame does one upload more than it was given | killed | killed | test_assetprefetch |
| `ap-sequence` | the uploads are not in the order of the requests | killed | killed | test_assetprefetch |
| `sm-progress-guard` | Progress answers from inside a tick | killed | killed | test_sceneload, test_simdriver |
| `sm-progress-said` | the refusal is logged on every call and not once | killed | killed | test_sceneload |
| `sm-progress-failed-done` | a failed decode is not finished, so a loading bar never fills | survived | killed | test_sceneload |
| `sm-progress-failed-count` | Progress does not say how many decodes failed | survived | killed | test_sceneload |
| `sm-isprepared-known` | a path nobody prepared is prepared (nothing of nothing is done) | killed | killed | test_sceneload |
| `sm-isprepared-available` | IsPrepared inside a tick answers | survived | survived | - |
| `sm-prepare-badfile` | a file that does not load is prepared (from the half a failed parse left in the staging registry) | killed | killed | test_sceneload |
| `sm-prepare-twice` | a second Prepare of a path replaces its batch and loses what the first asked for | killed | killed | test_sceneload |
| `sm-prepare-quiet` | the rehearsal writes the asset database's counts and warnings that belong to the real load | survived | killed | test_sceneload |
| `sm-prepare-colour` | a scene that reads its pictures as data has them decoded under the colour key | build-error | killed | test_sceneload |
| `sm-prepare-space` | a normal map is decoded under the colour key | killed | killed | test_sceneload |
| `sm-prepare-dedupe` | a texture named by two entities is two entries of the batch (and counted twice by Progress) | survived | killed | test_sceneload |
| `sm-prepare-asked` | with the cache off the batch lists decodes nobody asked for (Progress never fills) | build-error | killed | test_sceneload |
| `sm-prepare-derived` | the clips a sound cue names are not read ahead | survived | killed | test_sceneload |
| `sm-prepare-bulk` | the pictures and models of bulk rows (tile maps, terrain layers) are not read ahead | survived | killed | test_sceneload |
| `sm-prepare-empty` | an empty path is dereferenced as a file to read | survived | survived | - |
| `sm-wait-primary` | a swap of a scene whose decodes are not done goes ahead: the registries decode the same files again on the main thread | survived | killed | test_sceneload |
| `sm-wait-additive` | an additive load does not wait for the batch | killed | killed | test_sceneload |
| `sm-wait-entries` | waitForBatch waits for nothing | survived | killed | test_sceneload |
| `sm-keep-primary` | the swap drops the decodes the registries were about to take | killed | killed | test_sceneload |
| `sm-keep-leak` | the batch of a loaded scene is never let go of (a second load of the path finds it prepared) | killed | killed | test_sceneload |
| `sm-keep-additive` | an additive load that failed spends the batch (the retry has nothing prepared) | survived | killed | test_sceneload |
| `sm-keep-entries` | the swap stamps no decode as wanted by the load it just made | killed | killed | test_sceneload |
| `sm-endofload-primary` | a loaded scene ages nothing out of the cache | killed | killed | test_sceneload, test_assetprefetch |
| `sm-endofload-new` | a New scene ages nothing out of the cache | survived | killed | test_sceneload |
| `sm-endofload-failed` | a load that failed ages the cache (and the one that worked does not) | killed | killed | test_sceneload, test_assetprefetch |
| `sm-forget-shared` | unpreparing one scene drops a decode another prepared scene asked for | killed | killed | test_sceneload |
| `sm-unprepare-noop` | Unprepare leaves the batch and its decodes | killed | killed | test_sceneload |
| `sm-dtor-forget` | a manager that goes leaves its decodes in the process-wide cache | killed | killed | test_sceneload |
| `sm-prewarm-noop` | PrewarmStep uploads nothing | build-error | killed | test_assetprefetch |
| `sm-prewarm-budget` | PrewarmStep does one more upload than it was given | killed | killed | test_assetprefetch |
| `sd-tickscope` | a tick does not hold the scope: Progress answers from a layer | killed | killed | test_simdriver |
| `ts-depth-reset` | a tick that runs a tick leaves the scope when the inner one ends | killed | killed | test_sceneload |
| `ts-global` | the scope is the process's and not the thread's: a worker thread reads it as inside a tick | survived | killed | test_sceneload |
| `lo-hidden` | a --hidden capture switches the cache on | killed | killed | test_launchoptions |
| `lo-headless` | a --headless run switches the cache on | killed | killed | test_launchoptions |
| `lo-replay` | a --replay run switches the cache on | killed | killed | test_launchoptions |
| `js-handle-early` | a dispatch is done when its first group is | killed | killed | test_jobs |
| `js-handle-never` | a dispatch's handle is never done: every wait on it hangs | killed | killed | test_jobs |
| `md-wait-global` | computeTangents waits for the whole pool: a glTF decoded on a worker waits for itself | killed | killed | test_assetprefetch |
| `tr-take-skip` | the texture registry decodes what a worker already decoded | killed | killed | test_device |
| `tr-forgetpath` | a reloaded texture file keeps its stale decode in the cache | killed | killed | test_device |
| `mr-take-skip` | the mesh registry parses what a worker already parsed | killed | killed | test_device |
| `mr-forget` | a model that was reloaded keeps its stale parse in the cache | survived | killed | test_device |
| `ae-take-skip` | the audio engine decodes what a worker already decoded | killed | killed | test_assetprefetch |
| `ae-forget` | a clip that was reloaded keeps its stale decode in the cache | killed | killed | test_assetprefetch |

## The review pass (20 December 2026)

Two independent reviewers read X4 after it was built and found nineteen things; the fixes are in the card's "Review and fix pass". This section is the mutation record of that pass, and it answers one of the findings directly (**finding 7: steps 1 and 2 had no recorded mutation pass**: see the second paragraph at the top of this file). Two tools, one scratch worktree and one TSan tree:

- **Mutants** (`tools/mutants_x4_review.py`, run by the same `tools/run_mutants.py`): 45 of them, in two groups. (A) The fixes of the pass, one defect at a time: the owner filter of `JobHandle::Wait`, `SceneManager`'s `lost` count and batch key, `TextureRegistry::Prewarm`, the atomic glTF extraction, and the "reserve every number the counter ever handed out" alternative that finding 1 asked for (it must break the case that pins what holds, and does). (B) Steps 1 and 2, which nothing had mutated: the additive loader, `SceneMembership`, the `StateHash` folds, the recording's `additive` and `unload` lines, the asset database's thread-bound context and its lock.
- **Statement-deletion sweeps** (`tools/sweep.py`, S19's, with two changes of this pass: `SWEEP_SUITE_LIMIT` for how long a suite may run before it counts as a hang, and a device suite runs under `xvfb-run` with `SUPERSONIC_REQUIRE_DEVICE=1`, because without them `test_device` Skips, exits 0 and every mutant of it reads SURVIVED, which the first sweep of `TextureRegistry.cpp` did until it was found). `tools/run_sweeps_review.sh` lists the sweeps in the order they ran, the second tiers included.
- **A scratch worktree** (`/tmp/w4-mut-x4-review`, a detached checkout of `f710d67` with the pass's later source and test files copied in; its own Ninja Release tree with `SUPERSONIC_WERROR=ON`, and a ThreadSanitizer tree beside it: RelWithDebInfo, `-fsanitize=thread -fno-omit-frame-pointer`, the editor and the plugin off, no `-Werror`; removed afterwards). The label "(over two minutes: a hang)" in the sweeps' files is `sweep.py`'s own text: the sweeps up to and including `SceneManager.cpp`'s ran with 120 seconds, `JobSystem.cpp`'s with 40, `GltfLoader.cpp`'s with 60 and the second run of `TextureRegistry.cpp` with 200.

```bash
cd docs/planning/2026-12-19-x4-mutants/tools
MUTANTS_MODULE=mutants_x4_review MUTANTS_SUITE_LIMIT=60 python3 run_mutants.py <scratch worktree> <out dir> all > ../results/mutants-review-final.tsv
SWEEP_BASE=8583321 SWEEP_SUITE_LIMIT=40 bash run_sweeps_review.sh <scratch worktree> <out dir>
# the two lock mutants, which only ThreadSanitizer can tell:
git apply patches/s2-lock-stats.patch && ninja -C build-tsan test_assetdatabase && TSAN_OPTIONS=halt_on_error=1 build-tsan/tests/test_assetdatabase   # exit 66, a data race in stats()
```

### At a glance

| Pass | Result | File |
|---|---|---|
| Mutants, first run (the suites as the fixes left them, `f710d67`) | 46 mutants: 33 killed, 10 survived, 3 that did not build under `-Werror` | `results/mutants-review-first.tsv` |
| The 9 of the 13 that were not killed and not argued, again, with the new cases (`rv-isprepared-lost` is equivalent, and the other three are below) | 7 killed, 2 survived (`s1-add-raise-next` and `rv-gltf-reuse-always`, which had not built the first time and now did) | `results/mutants-review-second.tsv` |
| The two of them, again, with one more case each | 2 killed | `results/mutants-review-third.tsv` |
| **The whole list against the final tests** | **45 mutants: 42 killed, 3 survived** (`s1-hash-member-domain`, `s2-lock-stats`, `s2-lock-size`); the last two are **killed under ThreadSanitizer** by the case written for them, and the first is argued below | `results/mutants-review-final.tsv` |

A fourth mutant of the first run, `rv-isprepared-lost` (`IsPrepared` ignoring `lost`), is not on the final list: it survived, and it is equivalent (below), so the clause it mutated was deleted from the code.

Every new case of the pass that was written for a mutant that was alive has its failing run in that mutant's row: the first run is the suite passing with the bug in, the final run is the case catching it. The cases that cannot fail first on unmutated code (they pin what already held: finding 1's reload rule, finding 8's hash fold) are the same.

### What the first run asked for, and what became of each survivor

- **`rv-wait-null-matches`**: a handle's `Wait` also running the pool's anonymous jobs (those queued with `Execute`, which have no owner). The case that shows a wait running only its own work queued three decodes beside the dispatch and no anonymous job. It now queues an anonymous job FIRST, requires that neither wait ran it, and that it ran once at `JobSystem::Wait()`.
- **`rv-prewarm-decodes`, `rv-prewarm-held`**: `Prewarm` reading a file nobody had asked the cache for, and saying it had uploaded a picture the registry already held. The case checked the pictures and not the answers; it now checks the answers (false for a key never requested, false for a key held, true once and the registry one picture larger).
- **`s1-add-reserved-refs`**: a number that a live `EntityRef` still names, held by nobody (its entity was destroyed), was handed to the file's entity of that number, so the stale reference found a stranger. A case with a rig that follows a destroyed entity.
- **`s1-add-mint-off`**: a registry already in use that loads a file with no numbers numbered nothing. A case over `sceneA(false)`.
- **`s1-members-primary`**: `MembersOf(0)` was the entities carrying the marker by hand. A case that puts `SceneMember{0}` on an entity.
- **`s1-hash-member`, `rv-gltf-reuse-always`, `s1-add-raise-next`** did not build under `-Werror` (an unused variable) the first time; rewritten with `(void)x;` forms. Run again, `s1-hash-member` was killed (a case that moves one entity of an additive scene to another scene id, in a copy of the same world, and requires another hash), `rv-gltf-reuse-always` survived (**a stale extraction was never tested as stale**: a case writes a synthetic glTF with a 64-byte image, makes its extraction newer, then makes the model newer and requires the bytes written again) and `s1-add-raise-next` survived (a case in which the file's own counter is 52 while the world's is 22, and the entity the load has to number itself must be numbered past 52). Both killed in the third run.
- **`rv-isprepared-lost`**: equivalent, and removed from the code. `measure()` counts a released decode as `lost` and not as `done`, so `done == total` is already false for a batch with any; the `lost == 0` clause of `IsPrepared` said the same thing twice. It is gone, with a comment saying why, and `Prepare`'s own `lost == 0` test (which is not redundant) is held by `rv-prepare-lost-noop`.
- **`s2-lock-stats`, `s2-lock-size`**: the lock taken out of `AssetDatabase::stats()` and `size()`. A data race is not a wrong answer, so no plain run can tell: only ThreadSanitizer sees it, and the suite's concurrent cases read the CONTEXT's counts and the maps through `GuidForPath`, never the shared counts or the size while workers count and a scan replaces the maps. **Against the old suite both survive under ThreadSanitizer too** (exit 0, 361 checks; the logs are in the evidence), so this was a gap in the gate the card named, and not only in the plain run. `test_assetdatabase` has a new case (`testTheSharedCountsAndTheSizeAreReadUnderTheLockWhileOthersCountAndScan`: two resolvers with no load context, a reader of `stats()` and `size()`, and the main thread scanning) which is a consistency check everywhere and, under `tools/check.sh tsan` (the suite is on its list), kills both: exit 66 and `WARNING: ThreadSanitizer: data race ... AssetDatabase::stats() const` for the first, a race in the map's header for the second.

### The three that stay alive, and why

- **`s2-lock-stats` and `s2-lock-size` stay alive in a plain run** and are killed in a TSan run, which is the only run that can; the two are listed as killed under ThreadSanitizer above and not as killed by the suite everywhere. A tree that does not run `tools/check.sh tsan` has no gate on them.
- **`s1-hash-member-domain`** (the member term of the state hash without its own domain word). The word keeps the membership term from colliding with another term of the hash that happens to produce the same 64 bits; making a case in which the two terms do collide means constructing a world in which two different folds yield the same value, which is a property of a hash and not of a world. The one thing that sees it is a pinned golden of the hash of a world with an additive scene in it, and none exists: adding one would add a pin, which this pass does not do (`StateHash.cpp:534`, the same line the sweep finds). The hash term that IS observable (the scene an entity belongs to, the scene ids that are loaded, the entity count, the guard that keeps a world without any additive scene hashing as it always did) is held by four mutants, all killed.

### The statement-deletion sweeps

Every single-line statement the code gained since the base, deleted in turn; the suites that can see it are rebuilt and run; a hang counts as a kill. "Not a mutant" is a statement whose deletion does not compile (a declaration the next line uses).

| File | Lines swept | Candidates | Killed | Not a mutant | Survived, first run | What became of the survivors |
|---|---|---|---|---|---|---|
| `src/core/StateHash.cpp` | the lines X4 added | 10 | 2 | 7 | 1 | line 534, the member term's domain word: the mutant above |
| `src/core/SceneMembership.cpp` | the lines X4 added | 31 | 9 | 20 | 2 | 47, `Unload(0)`'s sentence: the refusal said nothing a test read, now it must name the primary scene, killed; 72, the unload's log line: a case reads the log and requires the sentence, killed |
| `src/core/SceneSerializer.cpp` | the lines X4 added | 54 | 21 | 27 | 6 | 906 `ResetStats` and 944 `ReportUnresolved` (a case that counts the unresolved references of an additive load once and starts each load's counts fresh), 958 and 962 (the sentences of the two refusals before the file is read), 907 `if (mint) EntityIds::Attach(registry)` (a file that only says where its counter stands, loaded into a world with no allocator: the counter is raised in the world the load made and a number a hand gave is indexed): all killed. **869 `AssetVersion::Migrate(root, version)` in the additive path stays**: the one migration that exists writes the `Physics` key, which an additive load never reads, so deleting the call changes nothing a program can see today; it stays because a later migration may write a key an additive load does read, and the sweep would then find it |
| `src/core/SceneManager.cpp` | 103 to 232 (`Prepare`, `IsPrepared`, `measure`, `Progress`) | 61 | 19 | 39 | 3 | 222, `progress.available = true` for a path nobody prepared: a check that the answer for an unknown path is available and not known, killed; **130** (`if (ref.row == nullptr \|\| ref.path.empty()) continue;`) and **142** (the `break;` of the audio case, which falls into `default: break;`) are equivalent, as `sm-prepare-empty` was in the first pass (every `Request*` of the cache refuses an empty path) |
| `src/core/JobSystem.cpp` | the lines X4 added | 40 | 21 | 16 | 3 | 180 (the null task's early `return`, which would fall into the wrapper and make the handle's error "bad_function_call" instead of "no task"), 190 and 194 (the two lines that log a job that threw, the only record of a throw nobody waits on): the null task's message is pinned and the two log lines are read from the log, all killed |
| `src/core/GltfLoader.cpp` | the review pass's lines (base `4b32229`) | 6 | 1 | 3 | 2 | **177** (`if (!fs::exists(outPath, existsEc)) return false;`) is equivalent: `last_write_time` of a file that is not there sets its error code and the line after it returns false for that, so the test said twice what the next line says; **200** (`if (extractionIsCurrent()) return ...` after a refused `Commit`) is the rename-over-an-open-file case, which Linux does not refuse and Windows does: **not testable on this machine**, and the handoff carries it |
| `src/renderer/TextureRegistry.cpp` | the review pass's lines | 3 | 1 | 2 | 0 | (the first run read 1 survivor and was the missing `xvfb-run`: see above) |

The first-tier and second-tier runs are side by side in `results/` (`sweep-*-rerun*.tsv`).

### What a pass like this does not say

A mutant that is killed says a test can fail; it does not say the test fails for the reason in the mutant's description (the table's "Caught by" is a suite and each row's message is in the `.tsv`). Everything here ran on GCC 13.3 and lavapipe; `test_device`'s mutants (`rv-prewarm-*`) are as strong as lavapipe's refusal of an oversize picture, which is a real `maxImageDimension2D` check and not a mock. The ThreadSanitizer tree built `test_assetdatabase`, `test_jobs`, `test_assetprefetch`, `test_sceneload` and `test_gltf` (three runs each, clean, at the review pass's tree); `test_device` was not built under it.

### Every mutant of the review pass

Columns: the mutant, what it does, how the first run read it, how the list reads at the end, and which suite(s) caught it in the final run. The exact text of each is in `tools/mutants_x4_review.py` and `patches/`.

| Mutant | What it does | First run | Final | Caught by |
|---|---|---|---|---|
| `rv-wait-any` | a handle's Wait runs ANY queued job again (a level's decodes on the main thread, and nested inside workers) | killed | killed | test_jobs |
| `rv-wait-filter-off` | the owner filter of tryRunOneJob is never applied | killed | killed | test_jobs |
| `rv-wait-owner-submit` | a Submit job is nobody's: its own Wait cannot run it, and waits for a worker that a small pool may not have | killed | killed | test_jobs |
| `rv-wait-owner-dispatch` | a Dispatch group is nobody's: a job that waits for its own dispatch on a pool smaller than the jobs waits for ever | killed | killed | test_jobs |
| `rv-wait-null-matches` | a handle's wait also runs the pool's anonymous jobs (Execute) | survived | killed | test_jobs |
| `rv-lost-done` | a released decode counts as finished: a batch the swap would find empty reads as prepared | killed | killed | test_sceneload |
| `rv-lost-uncounted` | a released decode is neither done nor lost nor pending | killed | killed | test_sceneload |
| `rv-isprepared-lost` | IsPrepared ignores `lost` | survived | code removed (equivalent; its patch no longer applies) | - |
| `rv-prepare-lost-noop` | a second Prepare of a batch that lost decodes says already prepared and asks for nothing | killed | killed | test_sceneload |
| `rv-batchkey-raw` | a scene prepared as "a/../b.scene" is not prepared as "b.scene" | killed | killed | test_sceneload |
| `rv-prewarm-caches-fallback` | a prewarm of a picture the device refuses caches the fallback it was given (kNoTexture) against the key | killed | killed | test_device |
| `rv-prewarm-decodes` | a prewarm that finds nothing ready reads the file on the main thread | survived | killed | test_device |
| `rv-prewarm-held` | a prewarm of a key the registry already holds says it uploaded one | survived | killed | test_device |
| `rv-prewarm-takes-first` | the app's first installer, in effect: a prewarm caches the checker for every picture it takes | killed | killed | test_device |
| `rv-gltf-inplace` | the extraction is written in place onto its final name (the version before the review pass) | killed | killed | test_gltf |
| `rv-gltf-reuse-always` | an extraction older than its model is reused (hot reload of an embedded texture stops working) | build-error | killed | test_gltf |
| `rv-reserve-every-id` | every number the counter ever handed out is withheld from an additive file: the case that pins what holds (a reload gets its numbers back) must fail | killed | killed | test_sceneload |
| `s1-add-no-marker` | the entities of an additive file carry no SceneMember: nothing can be unloaded | killed | killed | test_sceneload |
| `s1-add-reserved-off` | an additive file's id that a live entity holds is placed anyway (two entities, one id) | killed | killed | test_sceneload |
| `s1-add-reserved-refs` | an id a live entity's EntityRef still names is given to a new entity (the stale reference finds it) | survived | killed | test_sceneload |
| `s1-add-rewrite-off` | the file's references to a renumbered id are not rewritten | killed | killed | test_sceneload |
| `s1-add-raise-next` | the file's own NextEntityId never raises the counter | build-error | killed | test_sceneload |
| `s1-add-mint-off` | a registry already in use that loads a file with no ids numbers nothing | survived | killed | test_sceneload |
| `s1-add-id0` | scene 0 can be loaded additively: its entities carry the primary scene's marker | killed | killed | test_sceneload |
| `s1-add-already` | a scene id can be loaded twice: an unload takes both | killed | killed | test_sceneload |
| `s1-add-count` | LoadedScenes remembers no entity count (the hash folds it) | killed | killed | test_sceneload |
| `s1-add-ops` | an additive load does not count as an operation (the recording reads the counter) | killed | killed | test_sceneload |
| `s1-unload-keeps-all` | an unload destroys nothing | killed | killed | test_sceneload |
| `s1-unload-erases-none` | an unloaded scene is still loaded | killed | killed | test_sceneload |
| `s1-unload-ops` | an unload leaves no mark for the recording | killed | killed | test_replay,test_sceneload |
| `s1-members-primary` | MembersOf(0) is every entity that carries the marker by hand | survived | killed | test_sceneload |
| `s1-forgetall` | a Replace forgets no additive scene | killed | killed | test_sceneload |
| `s1-flatten-marker` | a Switch leaves the marker on the entities it keeps | killed | killed | test_sceneload |
| `s1-hash-entities` | the hash does not see how many entities a loaded scene made | killed | killed | test_sceneload |
| `s1-hash-sceneid` | the hash does not see which scene ids are loaded | killed | killed | test_sceneload |
| `s1-hash-guard` | a world that loaded and unloaded every scene hashes unlike one that never did (the guard) | killed | killed | test_sceneload |
| `s1-hash-member` | the hash does not see which scene an entity belongs to | build-error | killed | test_sceneload |
| `s1-hash-member-domain` | the member term has no domain word of its own | survived | survived (argued) | - |
| `s1-rec-kind` | an unload is recorded as an additive load | killed | killed | test_replay |
| `s1-rec-id` | the recording line carries no scene id | killed | killed | test_replay |
| `s1-rec-path` | an additive line carries no path | killed | killed | test_replay |
| `s2-ctx-global` | a load context is the process's, not the thread's: a worker's counts land in the main thread's context | killed | killed | test_assetdatabase |
| `s2-ctx-restore` | a nested context ends and the outer one is gone | killed | killed | test_assetdatabase |
| `s2-ctx-stats` | stats() on a thread with a context reads the shared counts | killed | killed | test_assetdatabase |
| `s2-lock-stats` | stats() reads the shared counts without the lock (a race: only a sanitizer sees it) | survived | killed under TSan | test_assetdatabase (TSan) |
| `s2-lock-size` | size() reads the map without the lock (a race: only a sanitizer sees it) | survived | killed under TSan | test_assetdatabase (TSan) |
