# S13 mutants, stage 3 (a HUD image by asset path)

One deliberate defect at a time in the code of stage 3 (`UIImageComponent::path`, `UIImageFiles::Load`, `UISystem`'s image block and `PrefetchImages`, the codec's `UIImage` key,
`AssetRepointer`, `UIImageStore`'s path half and its `Resolver()`), built in a scratch worktree (`git worktree add /tmp/w1-mut-s13c`, the stage's diff applied; the engine and the
suites, `SUPERSONIC_BUILD_EDITOR=OFF`) and run against the suites that can see it. **A suite that exits non-zero killed the mutant**; a mutant that does not compile under `-Werror` is not
run and is said so. The suites that need a device ran under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`, on lavapipe. Release, GCC 13.3. The earlier stages' mutants are in
[../2026-12-09-s13-mutants](../2026-12-09-s13-mutants/README.md).

The harness is `tools/run_mutants.py` (the S2 harness with a `suites` list per mutant: a mutant of the renderer's store names `test_gpupass`), the mutants are in `tools/mutants.py` and
`patches/` holds the mutation alone for every one of them. `tools/sweep.py` is the statement-deletion sweep: it deletes one single-line statement at a time from a range of lines, builds
only the suites asked for and runs them (a suite that runs past two minutes is a hang and counts as a kill).

Logs are kept outside git, in `/home/user/w2-evidence/S13/` (`mutants3b/run.tsv` is the 75-mutant run, `mutants3c.tsv` its three re-runs, `sweeps3*/` the sweeps).

## What the first run found, and what was done

The first run of 68 mutants (logs in `mutants3/`) had 16 survivors; each got a case in the suites or an explanation and the list was run again as the 75 below (the store's
mutants were rewritten when the Nearest design changed: see the stage's UPGRADING entry). In that second run ONE mutant (`s3-load-zero-size-ok`) is equivalent, two survived and one did
not compile; the two that survived got a case and were killed on a third run, and the one that did not compile was rewritten, and killed.

## The 75 mutants

### UIImageFiles::Load (the decode and the .meta)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-load-ignores-nearest` | a .meta asking for Nearest is not heard (pixel art comes out smooth) | test_assetdatabase |
| `s3-load-always-nearest` | every image is Nearest whatever its .meta says | test_assetdatabase |
| `s3-load-skips-alpha-fix` | the alpha-border fix the .meta asks for is never applied | test_assetdatabase |
| `s3-load-always-alpha-fix` | the alpha-border fix is applied to every image, asked or not | test_assetdatabase |
| `s3-load-meta-of-another-file` | the settings are read from a file that is not the image | test_assetdatabase |
| `s3-load-width-is-height` | the width reported is the height | test_assetdatabase |
| `s3-load-height-is-width` | the height reported is the width | test_assetdatabase |
| `s3-load-short-pixels` | the pixels handed over are three quarters of the image | test_assetdatabase |
| `s3-load-empty-path-tried` | an empty path is not refused before the decoder is asked | test_assetdatabase |
| `s3-load-ignores-reason-out` | the reason a load failed is dropped | test_assetdatabase |
| `s3-load-success-on-undecoded` | a file that does not decode is carried on with (a null decode is dereferenced) | test_assetdatabase |
| `s3-load-zero-size-ok` | a decode of zero size is accepted | **EQUIVALENT, not caught**: stb_image never returns a non-null decode of width or height 0 (it fails with "bad dimensions" first), so the guard is a belt over braces and no file can reach it |

### UISystem: which picture, which size, and the sampler switch

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-draw-texture-wins` | the generated handle is not ignored while a path is set | test_uilayer |
| `s3-draw-resolver-for-every-image` | a handle image with no path is asked of the resolver too (and loses its handle) | test_uilayer |
| `s3-draw-size-always-file` | the file size overrides an authored texture size | test_uilayer |
| `s3-draw-size-never-file` | the file size is not used when the authored one is zero (a path image never slices) | test_uilayer |
| `s3-draw-size-needs-both-zero` | a half-authored size (one axis zero) is kept, so the slice divides by zero | test_uilayer |
| `s3-draw-size-written-back` | the derived size is written back into the component (the scene would keep a number that goes stale) | test_uilayer |
| `s3-draw-no-resolver-draws-handle` | with no resolver a path image falls back to its handle | test_uilayer |
| `s3-draw-empty-resolver-called` | an empty std::function in the context is called (bad_function_call) | test_uilayer |
| `s3-draw-path-image-skipped` | a path image with no handle is skipped before it is resolved | test_uilayer |
| `s3-draw-path-handle-image-skipped` | a path image is never drawn | test_uilayer |
| `s3-draw-texture-zero-drawn` | a picture that could not be read is drawn with handle zero | test_uilayer |
| `s3-draw-slice-uses-component-size` | the slice is cut against the component's size, not the resolved one | test_uilayer |
| `s3-draw-sliced-uses-handle` | a sliced path image draws the component's handle | test_uilayer |
| `s3-draw-rounded-uses-handle` | a rounded path image draws the component's handle | test_uilayer |
| `s3-draw-plain-uses-handle` | a plain path image draws the component's handle | test_uilayer |
| `s3-draw-nearest-not-read` | the resolver's filter is not read | test_uilayer |
| `s3-draw-nearest-ignored` | a Nearest picture is drawn with the backend's linear sampler (what the first version of the card did, unseen) | test_uilayer, test_gpupass |
| `s3-draw-everything-crisp` | every path picture is drawn with the nearest sampler | test_uilayer, test_gpupass (the first form did not compile under `-Werror`: an unused variable; rewritten as `(nearest || !nearest) &&`) |
| `s3-draw-crisp-not-restored` | the sampler is left on nearest for whatever is drawn next (a linear picture after it comes out crisp, and so does text) | test_uilayer, test_gpupass |
| `s3-draw-crisp-no-switch-on` | the switch back to linear is made and the switch to nearest is not | test_uilayer, test_gpupass |
| `s3-draw-crisp-null-callbacks` | a draw with no backend callbacks adds null ones to the list | test_uilayer (SURVIVED the first run: the command sequence the test read ignored an empty command; it now reads one as `X`) |

### UISystem::PrefetchImages

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-prefetch-asks-nothing` | the prefetch asks for the images with no path and not for the ones with | test_uilayer |
| `s3-prefetch-asks-empty` | the prefetch asks for an empty path too | test_uilayer |
| `s3-prefetch-null-resolver` | the prefetch dereferences a context with no resolver | test_uilayer |
| `s3-prefetch-empty-resolver` | the prefetch calls an empty resolver | test_uilayer |

### ComponentCodec: the UIImage key, written

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-codec-no-guid` | the path is written without the file's identity, so a renamed PNG is not followed | test_serialize |
| `s3-codec-writes-zero-texturesize` | a derived (zero) texture size is written | test_serialize |
| `s3-codec-texturesize-both` | a texture size authored on one axis is not written | test_serialize |
| `s3-codec-border-swapped` | the border is written top first | test_serialize |
| `s3-codec-visible-inverted` | visibility is written inverted | test_serialize |
| `s3-codec-tint-alpha` | the tint's alpha is written as its blue | test_serialize, test_undo |
| `s3-codec-corner-dropped` | the corner radius is written as zero | test_serialize |
| `s3-codec-uvmax-from-uvmin` | the UV maximum is written from the minimum | test_serialize |
| `s3-codec-size-swapped` | the size is written height first | test_serialize, test_undo |
| `s3-codec-anchor-dropped` | the anchor is written as the default | test_serialize |

### ComponentCodec: the UIImage key, read

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-read-visible-default-false` | an absent Visible reads hidden | test_serialize |
| `s3-read-visible-ignored` | Visible is not read | test_serialize |
| `s3-read-border-right-wrong-index` | the right border is read from the bottom's slot | test_serialize |
| `s3-read-border-length-inverted` | a four-number border is refused | test_serialize, test_undo |
| `s3-read-texturesize-default` | an absent TextureSize reads as 1x1 and no longer asks the store for the file's size | test_serialize |
| `s3-read-path-ignores-guid` | the path is read without following the file's identity | test_serialize |
| `s3-read-corner-default` | an absent CornerRadius reads as 8 | test_serialize |
| `s3-read-tint-ignored` | the tint is not read | test_serialize, test_undo |
| `s3-read-offset-ignored` | the offset is not read | test_serialize |
| `s3-read-uv-ignored` | the UV maximum is not read | test_serialize |

### AssetRepointer

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-repoint-not-counted` | an image path is moved and not counted | test_assetdatabase |
| `s3-repoint-never` | an image path is never moved with its file | test_assetdatabase |

### UIImageStore: Acquire, SizeOf, Invalidate, HasPath, Destroy

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-store-no-normalise` | two spellings of one path are two images | test_gpupass |
| `s3-store-failures-not-cached` | an unreadable file is decoded again at every ask | test_gpupass |
| `s3-store-no-cache` | a path read twice makes two images | test_gpupass |
| `s3-store-nearest-dropped` | the answer never says Nearest | test_gpupass |
| `s3-store-always-nearest` | every answer says Nearest | test_gpupass |
| `s3-store-no-fit-check` | an image larger than the device can make is attempted | test_gpupass |
| `s3-store-sizeof-swapped` | SizeOf answers height by width | test_gpupass |
| `s3-store-invalidate-keeps-failure` | Invalidate does not forget a path that failed | test_gpupass |
| `s3-store-invalidate-no-destroy` | Invalidate forgets the path and leaks the image | test_gpupass |
| `s3-store-invalidate-unnormalised` | Invalidate does not normalise its argument | test_gpupass |
| `s3-store-invalidate-says-true` | Invalidate says it forgot a path it never had (the watcher would reload for nothing) | test_gpupass |
| `s3-store-haspath-unnormalised` | HasPath does not normalise | test_gpupass |
| `s3-store-destroy-keeps-paths` | Destroy leaves a path answering with a handle that is gone | test_gpupass |
| `s3-store-destroy-erases-all-paths` | Destroy forgets every path, not those of the handle | test_gpupass |

### UIImageStore::Resolver

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-resolver-drops-nearest` | the resolver the app publishes does not pass the filter on | test_gpupass |
| `s3-resolver-size-swapped` | the resolver answers height by width | test_gpupass (SURVIVED the first run: the one image it asked the resolver about was square; it now asks about the 8 x 4 one) |

## Statement-deletion sweeps

Each range was swept with the suites named; a deleted statement that does not build is "not a mutant" and is not counted as killed.

| Range | Candidates | Killed | Not a mutant (does not build) | Survived |
|---|---|---|---|---|
| `UIImageFiles.cpp` 1-44 (the whole file) | 15 | 7 | 8 | 0 |
| `UISystem.cpp` 598-668 (the image block), then 598-620 again | 16 | 5, then 7 | 8 | 3, then 0 |
| `UISystem.cpp` 880-887 (`PrefetchImages`) | 2 | 1 | 1 | 0 |
| `ComponentCodec.cpp` 715-731 (the `UIImage` write) | 11 | 11 | 0 | 0 |
| `ComponentCodec.cpp` 1447-1467 (the `UIImage` read) | 16 | 13 | 3 | 0 |
| `AssetRepointer.cpp` 60-80 | 3 | 1 | 1 | 1 (see below) |
| `UIImageStore.cpp` 60-184, then 70-98 again | 44 | 8, then 6 | 24 | 12, then 0 |

Survivors of the first pass and what became of them:

- `UISystem.cpp:599`, `:601`, `:619` (the visible / hidden / clipped test, the layer test and the clip scope of the image loop) are lines S13 did not write but whose ORDER it relies on (the
  resolver is asked after them: a layer that does not draw an image must not read its file). No suite looked at them for an image: new cases in `testAnImageByPathUsesTheResolverAndItsSize`
  (an invisible image, one under a switched-off entity, one on each of two layers, one inside a clipping parent and one scrolled out of it); the three were then killed.
- `UIImageStore.cpp:71` and `:73` (the two guards for an empty key) each covered the other for an empty path: merged into one guard on the normalised key, with a case for `"./"`, which
  normalises to nothing and used to be cached as a failure under the empty key; both of the remaining statements were then killed.
- `UIImageStore.cpp:81` and `:92` (the log line for a failed load and the one for a Nearest image): `test_gpupass` now reads them through `Log::Snapshot` (a failure is logged ONCE however
  often it is asked for, which the cache is for, and a Nearest image says so, which is how a crisp or smooth picture is traced to its `.meta`).
- **Pre-existing lines inside the swept ranges, not S13's and left alone:** `AssetRepointer.cpp:62` (`++result.componentFields` of the audio-source loop, which S13 sits beside) and, in
  `UIImageStore.cpp`, `Create` (`:61` `return 0` after a refused descriptor, `:65` `entry.handle = handle`), `Update` (`:129`, `:134`, `:140`) and `Destroy` (`:159`, `:178`, `:179`: the
  early return, `ImGui_ImplVulkan_RemoveTexture` and the image reset). They are the store as it was before S13 and nothing in S13's tests asks about them.
