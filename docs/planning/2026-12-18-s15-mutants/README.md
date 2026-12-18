# S15 mutants: what each one breaks, and which gate caught it

Patches against the S15 tree (each applies to the tip of `wave3/a` as it stood when it was made: `git apply` the one you want, build the suites below, run them, `git checkout -- src` to undo).
The scripts that ran the pass are not in git (they edit the working tree in place and need a clean `src/` and `tests/`); the results are in `/home/user/w3-evidence/S15/mut/results.tsv` on the cloud box.
A mutant is **killed** when a suite the pass runs fails on an assertion (or aborts) and **survived** when all seven pass. The seven suites the pass runs after each edit are `test_draworder`, `test_renderplan`,
`test_sprite`, `test_assetdatabase`, `test_serialize`, `test_undo` and `test_device` (under `xvfb-run`, `SUPERSONIC_REQUIRE_DEVICE=1`). No mutant survived the final tree.

## The thirty-nine hand mutants

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s15-m01-layer-after-depth` | the sorting layer compared after depth in the blended pass | test_draworder |
| `s15-m02-blended-rank-ascending` | a LOWER world y drawn first in the blended pass | test_draworder |
| `s15-m03-opaque-rank-ascending` | a LOWER world y drawn first in the opaque pass | test_draworder |
| `s15-m04-blended-nan-rank-first` | a NaN rank sorts FIRST in the blended pass | test_draworder |
| `s15-m05-opaque-earlyout-ignores-layer` | the opaque early-out does not see a layer | test_draworder |
| `s15-m06-opaque-earlyout-ignores-rank` | the opaque early-out does not see a y rank | test_draworder |
| `s15-m07-opaque-no-layer-key` | the opaque comparator has no layer | test_draworder |
| `s15-m08-rank-from-the-matrix-x` | the rank is read from the translation's x | test_draworder |
| `s15-m09-writer-writes-default-layer` | SortLayer written when it is the default | test_serialize |
| `s15-m10-reader-layer-through-float` | SortLayer read through a float | test_serialize |
| `s15-m11-reader-keeps-nonfinite-offset` | a non-finite YSortOffset read as it is | test_serialize |
| `s15-m12-setter-rewrites-unchanged` | the setter rewrites a .meta whose settings did not change | test_assetdatabase |
| `s15-m13-setter-does-not-need-a-meta` | the setter writes a .meta where none was readable | test_assetdatabase |
| `s15-m14-setter-drops-the-hash` | the setter loses the content hash | test_assetdatabase |
| `s15-m15-panel-apply-no-reload` | Apply does not call the reload hook | test_assetdatabase |
| `s15-m16-bake-no-y-flip` | the baked mesh is upside down | test_sprite |
| `s15-m17-hash-ignores-texture-height` | the content hash does not see the texture's height | test_sprite |
| `s15-m18-sync-always-uploads` | Sync uploads a second mesh on every change | test_sprite |
| `s15-m19-sizeafterscale-signed` | SizeAfterScale keeps a sign | test_sprite |
| `s15-m20-pixelsize-zero-is-a-size` | PixelSize answers a forgotten texture | test_device |
| `s15-m21-planpass-closes-every-draw` | PlanPass never joins a batch | test_renderplan |
| `s15-m22-set-key-ignores-clamp` | two sets that differ only in the clamp flag are one | test_renderplan |
| `s15-m23-pool-never-full` | the pool never says it is full | test_renderplan |
| `s15-m24-resolve-loop-hands-nineslice-the-cube` | the resolve loop does not leave a nine-slice's mesh alone | test_device |
| `s15-m25-bake-stretched-not-flagged` | the over-wide border draws one quad and does not say so | test_sprite |
| `s15-m26-opaque-sort-says-it-did-not-sort` | SortOpaqueDraws answers false after sorting | test_draworder |
| `s15-m27-opaque-sort-says-it-sorted-nothing` | SortOpaqueDraws answers true for a list it left alone | test_draworder |
| `s15-m28-yrank-ignores-the-offset` | the y rank has no offset | test_draworder |
| `s15-m29-yrank-off-is-zero` | a draw with y-sort off holds the rank 0 and so is an opinion | test_draworder |
| `s15-m30-plain-quad-no-bounds` | the plain quad keeps the (0,0,0) bounds of an empty mesh | test_sprite |
| `s15-m31-ninepatch-no-tangents` | the nine-patch mesh has no tangents | test_sprite |
| `s15-m32-plain-quad-no-tangents` | the plain quad has no tangents | test_sprite |
| `s15-m33-sync-keeps-the-size-a-no-wrote` | a registry that says no and writes a size is believed | test_sprite |
| `s15-m34-sync-forgets-the-slot-it-found` | a slice that finds its old mesh is not handed its id | test_sprite |
| `s15-m35-apply-with-a-hook-says-it-waits` | Apply's sentence with a hook says the settings wait | test_assetdatabase |
| `s15-m36-scaledrag-always-restarts` | the drag begins again every frame (the compounding defect) | test_sprite |
| `s15-m37-scaledrag-ignores-a-new-entity` | a drag on another entity inherits the first one's start | test_sprite |
| `s15-m38-scaledrag-end-keeps-active` | End leaves the drag active | test_sprite |
| `s15-m39-scaledrag-never-records-the-start` | the drag's start size is never recorded | test_sprite |

All thirty-nine are KILLED by the final tree. `s15-m28` first read COMPILE-ERROR (`-Werror=unused-parameter` on the offset it no longer used) and was re-made with `(void)offset;`;
`s15-m01` first read BAD-EDIT (its old text occurs twice in the file: made unique) and `s15-m17` COMPILE-ERROR (an unused parameter, the same fix).

### Survivors the mutation pass found, and the tests written for them

A mutant every gate misses is a finding. The first run of this list left two alive and the statement sweep below left seven more; each got a test, which was then shown to kill it:

| Survivor | What the missing test was | The test | Commit |
|---|---|---|---|
| `s15-m08` the y rank read from the matrix's x, not y | the gather's two push-backs each read the matrix element by hand and the tests fed a rank in directly | `RenderSystem::YRankOf(renderable, world)`, used by both gathers, held by `test_draworder` | `ce52c70` |
| `s15-m24` the resolve loop gives a nine-slice the built-in cube | the fake-uploader tests never run the real resolve loop | `test_device`: `testANineSliceKeepsItsOwnMeshAndBoundsWhenOnlyItsResolveChanges` runs `RenderSystem::SyncResources` over a nine-slice | `ce52c70` |
| sweep `bake-30`, `s15-m30` (the plain quad's `computeBounds()`) | the pivot test read the nine-patch path's bounds only | `testEveryShapeABakeCanTakeIsBoundedAndHasATangentLikeAGeneratedQuad`, all four shapes at a pivot that is not the middle | `f8f6c9a` |
| sweep `bake-25`, `bake-31`, `s15-m31`, `s15-m32` (the two `computeTangents()`) | no test looked at a tangent | the same case: every vertex of every shape has the tangent `ModelLoader::GenerateQuad` gives (checked against a generated quad, so the case cannot pass on zeros) | `f8f6c9a` |
| sweep `sync-07`, `sync-08`, `s15-m33` (the two `textureWidth = 0;` resets) | a registry's "no" was only ever tested with outputs left alone | `testAnAnswerOfNoIsNoSizeWhateverTheRegistryWroteBesideIt`: a fake whose "no" writes 64 x 64; the mesh is a plain quad AND the remembered hash is that of a size of nothing (the second check is what kills each reset alone: `bake` needs both numbers, so one stale number changes only the hash) | `f8f6c9a` |
| sweep `sync-21`, `s15-m34` (`slice.meshID = existing;`) | the "emptied and given a size again" case checked the registry calls and not the id the renderable ends up with | a check of both ids after the last sync | `f8f6c9a` |
| sweep `papply-09`, `s15-m35` (the Apply sentence with a reload hook) | the panel test looked for `Applied to <path>` only | the sentence with a hook says "read again" and not "next time", and the hookless one the reverse | `f8f6c9a` |

### A defect the sweep led to

Reading `third_party/imguizmo/ImGuizmo.cpp` for the sweep showed that the scale gizmo's handling of a nine-slice (step 4) compounds: ImGuizmo reports a scale cumulative since the mouse went down, and the box was
grown by that factor from its CURRENT size every frame. Fixed in `f8f6c9a` with `NineSliceSystem::ScaleDrag`, written against a stub that keeps the old behaviour (9 of 226 checks failed on it, the first reading 15 x 7.5 where 8 x 4 is right)
and held by `s15-m36`, `s15-m37`, `s15-m38` and `s15-m39`. **What no gate holds:** the call site in `InspectorPanel::RenderGizmo` (the order of `End`, the use of `IsUsing`, the restore of the scale) cannot be driven without a window and a pointer,
so a mutant there would survive (for example: `End` not called when the tool is let go would start the next drag from the last one's size). It is the first thing the owner's eyes look at (handoff, the nine-slice gizmo step).

## The statement sweep

Every statement of each pure function deleted one at a time (a statement is a line the function's body holds, a block's braces and comments excluded), the seven suites rebuilt and run after each. Results at the tree before the survivors' tests
(`ce52c70`) and, for the survivors, again at the tree after them (`resweep-*` rows):

| Function | Statements | Killed | Survived | Does not build |
|---|---|---|---|---|
| `RenderSystem::YRankFor` | 1 | 0 | 0 | 1 |
| `RenderSystem::YRankOf` | 1 | 0 | 0 | 1 |
| `RenderSystem::SortTransparentDraws` | 1 | 0 | 0 | 1 |
| its comparator | 7 | 6 | 0 | 1 |
| `RenderSystem::SortOpaqueDraws` | 6 | 2 | 1 (`break;`, equivalent) | 3 |
| its comparator | 3 | 2 | 0 | 1 |
| `addQuad` (NineSliceSystem.cpp) | 13 | 10 | 0 | 3 |
| `NineSliceSystem::Bake` | 33 | 9 | 5 (2 `reserve`, equivalent; 3 `compute*`, fixed) | 19 |
| `NineSliceSystem::ContentHash` | 14 | 9 | 0 | 5 |
| its `mix` lambda | 3 | 1 | 0 | 2 |
| `NineSliceSystem::MeshKey` | 1 | 0 | 0 | 1 |
| `NineSliceSystem::SizeAfterScale` | 2 | 0 | 0 | 2 |
| its `axis` lambda | 2 | 1 | 0 | 1 |
| `NineSliceSystem::Sync` | 26 | 11 | 3 (fixed) | 12 |
| `NineSliceSystem::ScaleDrag::Frame` (added after the first sweep) | 4 | 2 | 0 | 2 (`startSize = currentSize;` is `s15-m39`) |
| `AssetDatabase::IsTexturePath` | 6 | 1 | 0 | 4, and one (`if (dot == npos) return false;`) that makes `substr(npos)` throw: `test_assetdatabase` aborts, which the pass's regex did not read as a failure (INCONCLUSIVE; the log says `Subprocess aborted`): KILLED |
| `AssetDatabase::ReadTextureSettings` | 7 | 4 | 0 | 3 |
| `AssetDatabase::SetTextureSettings` | 12 | 8 | 0 | 4 |
| `AssetDatabase::PixelArtPreset` | 6 | 3 | 1 (`preset.fixAlphaBorder = false;`, equivalent) | 2 |
| `TextureImportPanel::Open` | 13 | 9 | 0 | 4 |
| `TextureImportPanel::Apply` | 11 | 9 | 1 (the "read again" return, fixed) | 1 |
| `TextureRegistry::PixelSize` | 5 | 1 | 0 | 4 |

"Does not build" is a deletion the compiler refuses under `-Werror` (an unused variable or parameter, a missing return, a use of what the statement declared). It is not a surviving mutant, and it is not a test either: the build is the gate that
holds it. The statements that matter among them are covered by a hand mutant above (the sole `return` of `YRankFor` by `s15-m28` and `s15-m29`, of `SortOpaqueDraws` by `s15-m26` and `s15-m27`).

### Survivors argued equivalent

- `sortO-02`, the `break;` after the opaque early-out finds an opinion: the loop would go on scanning a list it already knows has one. Performance only; no input changes.
- `bake-19` and `bake-20`, `out.vertices.reserve(...)` and `out.indices.reserve(...)`: capacity, never contents.
- `preset-04`, `preset.fixAlphaBorder = false;` in `PixelArtPreset`: the member's default is false, so the line says it twice. (The preset's other three fields are each killed.)

### How the pass was run, and a deviation

The card asked for mutants in a scratch worktree. A second tree's full build (209 steps, with the other two lanes building on the same four cores) was too slow, so the pass edits `/home/user/w3a` in place: one patch applied, the seven suites rebuilt by `ninja -j2`, run by `ctest`,
`git checkout -- <the files>` and a check that `git status` shows nothing under `src/` and `tests/`; the driver refuses to start if either holds an uncommitted change, so no edit of mine could be reverted by it. Nothing of any mutant is in the history.

## The review pass: thirty-five more mutants, aimed at what the two reviewers' findings made (`s15r-m40` to `s15r-m74`)

Two independent reviewers read steps 1 to 5 and reported twelve findings; the fixes (`ce17445` to `43c9320`) added a finite check to `Bake`, a `bakedFor` owner to the nine-slice scratch, a removal listener, a function for the draw gather
(`RenderSystem::GatherDraws`) and a per-path memory of unapplied edits in the Texture Import panel. The original pass above says "39 of 39 killed" and did not cover any of them: **it also did not cover the gather step at all**, which was inline in
`Render` where no suite could run it (finding 4, a mutant that made every sorted draw layer 0 survived all seven suites). So the fixes were mutated the same way, one defect at a time.

**How it ran, and one difference from the first pass.** In a scratch worktree (`/tmp/w3-mut-s15`, a detached checkout of the tip, removed afterwards, configured with `-DSUPERSONIC_BUILD_EDITOR=OFF -DSUPERSONIC_WERROR=ON`), not in
`/home/user/w3a`, so the tree under review was never touched. Each edit is one string replacement that must occur exactly once (an edit that matched twice was made unique first), the driver builds `test_sprite`, `test_assetdatabase` and
`test_device` (under `xvfb-run`, `SUPERSONIC_REQUIRE_DEVICE=1`) and classifies the run as KILLED (a suite fails an assertion), SURVIVED, COMPILE-ERROR or BAD-EDIT, saves `git diff` as the patch, and reverts. The driver and the
logs are outside git (`/home/user/w3-evidence/S15/mutr/`). A patch applies to the tip it was made at: `s15r-m40` to `m41`, `m45` to `m63` and `m65` to `m74` to `12e1f89`, `m42` to `m44` and `m64` to `43c9320`.
The older `s15-m12-setter-rewrites-unchanged` was run again against the changed modification-time test (finding 3): killed, `test_assetdatabase` 336 checks, 2 failures.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s15r-m40-finish-never-refuses` | Bake's finish accepts a mesh that holds a non-finite number | test_sprite |
| `s15r-m41-finish-forgets-the-tangents` | the finite check does not look at the tangents | test_sprite |
| `s15r-m42-finish-forgets-the-positions` | the finite check does not look at the positions | **survived the first run**; killed by test_sprite after `43c9320` |
| `s15r-m43-finish-forgets-the-uvs` | the finite check does not look at the uvs | **survived the first run**; killed by test_sprite after `43c9320` |
| `s15r-m44-finish-forgets-the-bounds` | the finite check does not look at the bounds | **survived the first run**; killed by test_sprite after `43c9320` |
| `s15r-m45-finish-leaves-the-mesh` | a refused bake leaves its vertices in the mesh | test_sprite |
| `s15r-m46-finish-keeps-the-report` | a refused bake leaves its report saying it drew patches | test_sprite |
| `s15r-m47-sync-does-not-reset-the-hash` | a component on another entity keeps the hash it was copied with | test_sprite |
| `s15r-m48-sync-does-not-reset-the-mesh` | a component on another entity keeps the mesh id it was copied with | **SURVIVED**: argued equivalent below |
| `s15r-m49-sync-never-remembers-the-owner` | the owner is never written, so every frame is a foreign one | test_sprite |
| `s15r-m50-sync-trusts-any-owner` | the foreign-scratch test never fires | test_sprite |
| `s15r-m51-sync-never-watches` | Sync does not connect the removal listener | test_sprite and test_device |
| `s15r-m52-listener-keeps-the-mesh` | the listener leaves the renderable's mesh id | test_sprite and test_device |
| `s15r-m53-listener-keeps-the-signature` | the listener leaves the resolved signature, so nothing re-resolves | test_sprite and test_device |
| `s15r-m54-watch-connects-every-time` | the context marker is not consulted: one more connection a frame | **SURVIVED**: argued equivalent below |
| `s15r-m55-gather-opaque-layer-zero` | the opaque gather hands the sort layer 0 | test_device |
| `s15r-m56-gather-blended-layer-zero` | the blended gather hands the sort layer 0 | test_device |
| `s15r-m57-gather-opaque-no-rank` | the opaque gather hands the sort no y rank | test_device |
| `s15r-m58-gather-blended-no-rank` | the blended gather hands the sort no y rank | test_device |
| `s15r-m59-gather-does-not-sort-opaque` | the gather does not sort the opaque list | test_device |
| `s15r-m60-gather-does-not-sort-blended` | the gather does not sort the blended list | test_device |
| `s15r-m61-gather-keeps-the-opaque-list` | the gather appends to the opaque list it was handed | test_device |
| `s15r-m62-gather-keeps-the-blended-list` | the gather appends to the blended list it was handed | test_device |
| `s15r-m63-gather-draws-the-invisible` | the gather does not skip an invisible renderable | test_device |
| `s15r-m64-gather-draws-the-switched-off` | the gather does not skip a switched-off entity | test_device (its first form did not compile under WERROR: an unused variable; rewritten) |
| `s15r-m65-gather-forgets-the-culled` | the gather does not count what it culled | test_device |
| `s15r-m66-gather-forgets-the-blended` | the gather does not count what it diverted | test_device |
| `s15r-m67-gather-ignores-the-sort-key` | the opaque gather hands the sort sortKey 0 | test_device |
| `s15r-m68-gather-depth-the-wrong-way` | the blended depth is measured against the view direction | test_device |
| `s15r-m69-gather-forgets-the-gather-order` | every blended draw is gathered at index 0 | test_device (since `12e1f89`; it SURVIVED the suite as it stood at `6930e5e`) |
| `s15r-m70-panel-keeps-nothing` | opening another texture drops the edits (the first version) | test_assetdatabase |
| `s15r-m71-panel-never-forgets` | taking the kept edits back leaves a copy behind | test_assetdatabase |
| `s15r-m72-panel-keeps-a-clean-copy` | a texture left clean is kept too | test_assetdatabase |
| `s15r-m73-panel-never-gives-them-back` | kept edits are dropped when their texture is opened again | test_assetdatabase |
| `s15r-m74-panel-discards-on-a-reclick` | a click on the open texture discards its edits | test_assetdatabase |

Of the thirty-five, twenty-nine were killed on the first run, five survived it (m42, m43, m44, m48, m54) and one (m64) did not compile and was rewritten. **Thirty-three are killed in the end and two (m48, m54) survive the final tree, argued equivalent below.** m69 is among the twenty-nine only because the tie case below was already in the tree: run against `test_device` as it stood one commit earlier (`6930e5e`) it SURVIVES.

### Survivors the review pass found, and the test written for them

- **`s15r-m42`, `m43`, `m44`** (delete the finite check of the positions, of the uvs, of the bounds): all three survived, because for any input `Bake` can be given they are not seen. A position that is not finite makes
  `computeTangents` produce a NaN tangent (an infinite edge normalises to NaN), the uvs stay in the picture, and the bounds are a function of the positions, so the tangents' check refused every bake the other three would have. They are
  still the right checks (they are what a change to the tangents' arithmetic would otherwise leave unguarded), so the predicate became `NineSliceSystem::MeshIsFinite` (public, static) and `test_sprite` builds a baked mesh,
  puts one NaN and one infinity into each of fifteen places (a position's three numbers, a uv's two, a tangent's four, the bounds' six) in the LAST vertex, and wants `false` each time (32 checks, 259 to 291). All three are killed by it. This
  case could not fail first as written, since the function it holds existed: it exists to kill these three.
- **`s15r-m69`** (every blended draw gathered at index 0) survived the first form of `test_device`'s gather case, because the blended sort is a total order and the index is only the last tie-break: two draws equal in everything the
  comparator reads came out in the registry's order whatever number they carried. `testTheGatherHandsTheSortsTheLayerAndTheRankOfEachRenderable` gained 40 equal blended draws, whose output order must be the registry view's and whose
  `gathered` indices must be 0 to 39 (`12e1f89`); killed.

### Survivors argued equivalent

- **`s15r-m48`** (a foreign component keeps the mesh id it was copied with): `NineSliceSystem::Sync` resets `bakedHash` to 0 in the same block, and `ContentHash` never returns 0 (it maps 0 to 1), so the hash always differs from the stored
  one, and both branches that follow (`Bake` refused, or uploaded or replaced) assign `slice.meshID` before `renderable.meshID` is written from it. The reset is the invariant spelled out ("a copy holds no mesh of its own"), and nothing reads
  the old value before it is overwritten. Deleting `bakedHash = 0` instead (`m47`) is killed.
- **`s15r-m54`** (`WatchRemovals` does not look for its marker in the registry's context, so it connects the listener on every call): EnTT's `sink::connect` of a free function first disconnects an equal listener, so connecting it again
  changes nothing a registry can show: the listener list is the same, the entity is handed back once. What the marker saves is a disconnect and a connect per frame, a cost, and no timing is a pass or a fail here.
