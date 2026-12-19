# X4 mutation pass (card X4, branch `wave4/e`, 19 December 2026)

What was done to the code X4 added, to find out whether the tests that came with it can fail. Nothing here is run by `ctest` or by CI: it is the record of one pass, with the tool that made it, so a later change to the same code can run it again.

One kind of mutation, in a scratch worktree (`/tmp/w4-mut-x4`, a detached checkout of `0b685f2`, the commit that ends step 5, with its own Ninja Release tree, `SUPERSONIC_WERROR=ON`, and the tests of the pass copied in; removed afterwards) and never in the working tree:

**Hand-written mutants** (`tools/mutants_x4.py`, run by `tools/run_mutants.py`, S19's harness): 79, each one edit of one place in the source, each with the reason it should matter. `patches/` holds each as a unified diff. A mutant is built, the suites that can see it are run, and it is KILLED when one of them fails (a hang over two minutes counts), SURVIVED when none does, BUILD-ERROR when `-Werror` refuses it. **Two changes to the harness:** `test_device` runs under `SUPERSONIC_REQUIRE_DEVICE=1 xvfb-run -a` with no address-space cap (lavapipe maps far more than the 3 GB the other suites run under), and a mutant lists the suites that can see it (`test_assetprefetch` and `test_sceneload` by default, with `test_device`, `test_jobs`, `test_launchoptions` and `test_simdriver` where the mutant is theirs).

**No statement-deletion sweep was run.** The card asked for six to twelve mutants and 79 were written because the code is concurrent (a test that cannot fail on a dedupe, a take that does not wait or a release that counts wrongly would pass and be wrong), and the time a sweep takes (about forty minutes for ten files in S19's pass) went to the gates. `sweep.py` is not copied here for that reason; S19's is the one to use (`docs/planning/2026-12-19-s19-mutants/tools/sweep.py`, with `SWEEP_BASE=858332129a9de79ea9975fff7f41c0148cb18c01`), over `AssetPrefetch.cpp` and the lines X4 added to `SceneManager.cpp`, `SceneSerializer.cpp` and `JobSystem.cpp`.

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
