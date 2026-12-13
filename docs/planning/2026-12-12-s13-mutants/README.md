# S13 mutants, stage 3 (a HUD image by asset path)

One deliberate defect at a time in the code of stage 3 (`UIImageComponent::path`, `UIImageFiles::Load`, `UISystem`'s image block and `PrefetchImages`, the codec's `UIImage` key,
`AssetRepointer`, `UIImageStore`'s path half and its `Resolver()`), built in a scratch worktree (`git worktree add /tmp/w1-mut-s13c`, the stage's diff applied; the engine and the
suites, `SUPERSONIC_BUILD_EDITOR=OFF`) and run against the suites that can see it. **A suite that exits non-zero killed the mutant**; a mutant that does not compile under `-Werror` is not
run and is said so. The suites that need a device ran under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`, on lavapipe. Release, GCC 13.3. The earlier stages' mutants are in
[../2026-12-09-s13-mutants](../2026-12-09-s13-mutants/README.md).

The harness is `tools/run_mutants.py` (the S2 harness with a `suites` list per mutant: a mutant of the renderer's store names `test_gpupass`), the mutants are in `tools/mutants.py` and
`patches/` holds the mutation alone for every one of them, each made against the file as that run began, **at the tip `94a76d5`** (every patch applies there with `git apply --check`; four of the
stage-3 and stage-4 ones were stale when the review pass looked at them and were regenerated from the harness definitions, and seventeen of the stage-4 ones that mutate `UIFonts.cpp` (`Define`, the flush, the context hook and the magic-number check) no longer
apply to the tip, because the review pass of 13 December rewrote those functions: they are history, as the mutants that name `looksLikeAFont` are, and [../2026-12-13-s13-mutants](../2026-12-13-s13-mutants/README.md) holds the mutants of the code that replaced them). `tools/sweep.py` is the statement-deletion sweep: it deletes one single-line statement at a time from a range of lines, builds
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

# S13 mutants, stage 4 (named UI font faces)

Same harness, same scratch worktree and the same rules as stage 3 above, with the mutants of this stage in `tools/mutants4.py` (`MUTANTS_MODULE=mutants4 python3 tools/run_mutants.py WT OUT [ids]`;
`run_mutants.py` takes the module from that variable and defaults to `mutants`, so the stage-3 run is as it was). `patches/s4-*.patch` holds the mutation alone for every one of them.
The code is `UIFonts.cpp` (the table, the faces, the build into a context and the hook that forgets a context that goes away), the face lookup at each place `UISystem.cpp` measures
or draws text, the codec's `Font` key, `GameRuntime`'s table rule, `--fonts`, and the packager. Logs are in `/home/user/w2-evidence/S13/` (`mutants4/run-first-pass.tsv`,
`mutants4b/run.tsv`, `mutants4c/` and `mutants4d/` (the re-runs after the hook test and after the sweep), `mutants4app.tsv`, `sweep-uifonts.tsv`).

## What the first run found, and what was done

The first run of 108 mutants killed 73. The 35 that did not (some of them did not compile under `-Werror`, an unused parameter or variable, and were rewritten with `(void)x;`, which is a
mutation of the same line) led to code and to tests, and the list was run again as the 110 below:

- **A face with no name in a table was skipped without a word** (`s4-table-name-empty-accepted`): `"": [...]` was defined as a face nobody can name, and the table said ok. It is refused
  now, with the same kind of sentence as the other refusals, and a case.
- **The context hook did the face re-queuing itself** (a loop over every face that the next flush also does): the duplicate was dropped, which left the hook with one job (forget the
  context that went away), and the mutants of the dropped half went with it.
- **Cases that were not there:** a face defined again after it was built (built again from its new file, and the stale font is not handed out meanwhile), two live contexts (each gets
  the faces and only a destroyed one forgets them), every kind of font file let through and only those (an OpenType file with CFF outlines, a collection, the old Mac `true` tag, a web
  font, zero-body magic files, a short file) with a fixture of each, the label's drop shadow in its face glyph for glyph, the caret placed by the field's face, a face file that is a
  folder, a missing file said once however many contexts name it, `Reset` leaving no ghost, the parser's own reason in the message, the codec's escaping of a face name in all three
  components, the manifest rule with no existence check given, packaging a loose font in `assets/fonts` and a face that is not there.
- **The magic-byte guard was tested with junk behind the tag**, and stb_truetype reads a junk table directory past the end of the buffer (which is undefined, and in one red run accepted
  the file): the fixtures are zero bytes behind the tag now.

## The 110 mutants (106 killed, 4 equivalent)

### UIFonts::Define and the order of the faces

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-define-empty-name` | a face with no name is defined | `test_uitext` |
| `s4-define-no-files` | a face with no file is defined | `test_uitext` |
| `s4-define-empty-file-name` | a face with an empty file name in its list is defined | `test_uitext` |
| `s4-define-order-lost` | a new face is not put in the definition order (Files() and the build lose it) | `test_uitext`, `test_packaging` |
| `s4-define-order-duplicated` | a face defined again is listed twice in the definition order | EQUIVALENT: `Files()` lists each file once and the flush skips a face already queued, so the doubled entry is never seen |
| `s4-define-keeps-built-font` | a face defined again keeps the font it was built with | `test_uitext` |
| `s4-define-not-requeued` | a face defined again is not built again | `test_uitext` |
| `s4-define-files-not-replaced` | a face defined again keeps its old files | `test_uitext`, `test_packaging` |
| `s4-define-generation-not-bumped` | defining a face does not move Generation() | `test_uitext` |

### UIFonts::LoadTable (the JSON table)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-table-cwd-relative` | a face file is relative to the working directory and not to the table | `test_uitext` |
| `s4-table-path-not-kept` | TablePath() does not say where the table was read from (the packager cannot copy it) | `test_uitext`, `test_packaging` |
| `s4-table-root-not-object` | a table that is JSON and not an object is not refused here | `test_uitext` |
| `s4-table-no-fonts-key` | the Has() half of the Fonts check is gone | EQUIVALENT: a missing key reads as null and is not an object, so the second half of the check refuses it with the same sentence |
| `s4-table-fonts-not-object` | a Fonts value that is not an object is accepted | `test_uitext` |
| `s4-table-empty-list-ok` | a face with an empty file list is accepted | `test_uitext` |
| `s4-table-non-string-file-ok` | a file name that is a number is accepted (read as an empty name, refused: the check is doubled) | EQUIVALENT: a number reads as an empty name through `AsString("")` and the empty-name check refuses it, with the same sentence |
| `s4-table-empty-file-ok` | an empty file name is accepted in a table | `test_uitext` |
| `s4-table-bad-face-not-refused` | a face that is not a list of file names is passed over without a word | `test_uitext` |
| `s4-table-bad-face-not-stopped` | a bad face sets the message and the table goes on and says ok | `test_uitext` |
| `s4-table-count-none` | no face is counted | `test_uitext` |
| `s4-table-not-defined` | a face of a good table is counted and not defined | `test_uitext` |
| `s4-table-open-reason` | a table that cannot be opened is refused without a reason | `test_uitext` |
| `s4-table-parse-reason` | the parser's own reason is dropped from the message | `test_uitext` |
| `s4-table-name-empty-accepted` | a face with no name in a table is skipped and the table says ok | `test_uitext` |

### UIFonts::FlushPending (the build into a context)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-flush-no-default-first` | the first face of the table becomes the default font of every label that names none | `test_uitext` |
| `s4-flush-default-added-again` | the default font is added again before every face | `test_uitext` |
| `s4-flush-merge-always` | the first file of a face is merged into the font before it (the default) | `test_uitext` |
| `s4-flush-merge-never` | the later files of a face are separate fonts and not a fallback | `test_uitext` |
| `s4-flush-owned-by-atlas-false` | the atlas does not free the font bytes (a leak: only LeakSanitizer sees it) | `test_uitext` |
| `s4-flush-no-magic-check` | a file that is not a font reaches ImGui's loader | `test_uitext` |
| `s4-magic-otto` | an OpenType file with CFF outlines is not a font | `test_uitext` |
| `s4-magic-true` | an old Mac TrueType file is not a font | `test_uitext` |
| `s4-magic-ttcf` | a collection is not a font | `test_uitext` |
| `s4-magic-truetype` | a TrueType file is not a font | `test_uitext` |
| `s4-magic-length` | a file of 4 to 11 bytes is read as having a font header | `test_uitext` |
| `s4-flush-said-every-time-unreadable` | a file that cannot be read is said again at every build | `test_uitext` |
| `s4-flush-said-every-time-not-font` | a file that is not a font is said again at every build | `test_uitext` |
| `s4-flush-said-every-time-imgui` | a file ImGui refuses is said again at every build | `test_uitext` |
| `s4-flush-nothing-said-unreadable` | a file that cannot be read is never said | `test_uitext` |
| `s4-flush-no-primary` | no file becomes the face (every face resolves to nothing) | `test_uitext` |
| `s4-flush-context-not-recorded` | the context the faces were built into is not remembered | `test_uitext` |
| `s4-flush-no-context-guard` | a flush with no ImGui context is not a no-op | `test_uitext` |
| `s4-flush-generation-always` | a flush that built nothing moves Generation() | `test_uitext` |
| `s4-flush-generation-never` | a flush that built faces does not move Generation() | `test_uitext` |
| `s4-flush-new-context-not-requeued` | a second live context starts with the faces marked built | `test_uitext` |

### The context hook, Resolve, Has, Files, MissingFiles, Reset

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-hook-not-registered` | a context that goes away is not heard: its faces are believed built into the next one at its address | `test_uitext` |
| `s4-hook-keeps-record` | a context that goes away leaves the build record pointing at its address | `test_uitext` |
| `s4-hook-any-context` | the end of ANY hooked context forgets the build record, the live one's too | `test_uitext` |
| `s4-hook-hooked-not-cleared` | a context that was hooked and went away is believed still hooked | `test_uitext` (SURVIVED the first run: only two contexts in a row; the test now makes four, and the mutant is killed on context 3) |
| `s4-resolve-ignores-context` | a face built into another context is handed out | `test_uitext` |
| `s4-has-never` | Has() says no to every name | `test_uitext` |
| `s4-files-not-deduped` | a file two faces share is listed twice | `test_uitext` |
| `s4-files-alphabetical` | Files() lists in alphabetical order of the faces and not as they were defined | `test_uitext` |
| `s4-missing-directory-ok` | a directory named as a font file counts as there | `test_uitext` |
| `s4-missing-never` | MissingFiles() finds nothing missing | `test_uitext` |
| `s4-reset-keeps-faces` | Reset forgets the order and keeps the faces | `test_uitext` |
| `s4-reset-keeps-order` | Reset keeps the order and forgets the faces | `test_uitext` |
| `s4-reset-keeps-table-path` | Reset keeps the table path | `test_packaging` |
| `s4-reset-keeps-reported` | Reset keeps the list of files already said unreadable | `test_uitext` |

### The face a component draws and measures in (UISystem)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-face-ignores-name` | no component's face is looked up | `test_uitext` |
| `s4-face-unknown-is-null` | a name that is not a built face gives a null font | `test_uitext` |
| `s4-stack-measure-default` | a stack row measures a label in the default font | `test_uitext` |
| `s4-button-face-default` | a button's caption is measured and drawn in the default font | `test_uitext` |
| `s4-button-draw-default` | a button's caption is measured in its face and drawn in the default font | `test_uitext` |
| `s4-field-face-default` | a field is measured and drawn in the default font | `test_uitext` |
| `s4-field-draw-default` | a field's text is measured in its face and drawn in the default font | `test_uitext` |
| `s4-field-caret-default` | the caret is placed by the default font's widths | `test_uitext` |
| `s4-text-face-default` | a label is measured and drawn in the default font | `test_uitext` |
| `s4-text-draw-default` | a label is measured in its face and drawn in the default font | `test_uitext` |
| `s4-text-shadow-default` | a label's shadow is drawn in the default font | `test_uitext` |

### The codec: the Font key of a label, a button and a field

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-codec-text-font-not-written` | a label's face is not saved | `test_serialize`, `test_undo` |
| `s4-codec-text-font-always-written` | a label that names no face is saved with an empty Font key (every old scene would change on save) | `test_serialize` |
| `s4-codec-text-font-unescaped` | a label's face name is written without escaping | `test_serialize` |
| `s4-codec-button-font-not-written` | a button's face is not saved | `test_serialize`, `test_undo` |
| `s4-codec-button-font-always-written` | a button that names no face is saved with an empty Font key | `test_serialize` |
| `s4-codec-button-font-unescaped` | a button's face name is written without escaping | `test_serialize` |
| `s4-codec-field-font-not-written` | a field's face is not saved | `test_serialize`, `test_undo` |
| `s4-codec-field-font-always-written` | a field that names no face is saved with an empty Font key | `test_serialize` |
| `s4-codec-field-font-unescaped` | a field's face name is written without escaping | `test_serialize` |
| `s4-codec-text-font-not-read` | a label's face is not read | `test_serialize`, `test_undo` |
| `s4-codec-button-font-not-read` | a button's face is not read | `test_serialize`, `test_undo` |
| `s4-codec-field-font-not-read` | a field's face is not read | `test_serialize`, `test_undo` |
| `s4-codec-text-font-default-name` | a label with no Font key reads as naming a face | `test_serialize` |

### The manifest's Fonts key and the rule that picks the table (GameRuntime)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-manifest-key-ignored` | the manifest's Fonts key is not read | `test_gameruntime` |
| `s4-manifest-key-always-written` | a manifest with no font table is written with an empty Fonts key | `test_gameruntime` |
| `s4-manifest-key-never-written` | a font table is not written to the manifest | `test_gameruntime` |
| `s4-manifest-key-unescaped` | the table's path is written to the manifest without escaping | `test_gameruntime` |
| `s4-pick-option-ignored` | --fonts does not beat the manifest | `test_gameruntime` |
| `s4-pick-manifest-beats-option` | the manifest's table beats --fonts | `test_gameruntime` |
| `s4-pick-no-game-folder` | the manifest's table is never looked for in the game's folder | `test_gameruntime` |
| `s4-pick-folder-unchecked` | the game folder's copy is taken whether it is there or not | `test_gameruntime` |
| `s4-pick-folder-needs-no-exists-fn` | a null existence check is called | `test_gameruntime` |
| `s4-pick-manifest-fallback-lost` | a manifest table that is not in the game folder is not used as written | `test_gameruntime` |
| `s4-pick-convention-ignored` | assets/fonts/fonts.json is not found by convention | `test_gameruntime` |
| `s4-pick-convention-always` | the conventional path is returned whether it is there or not | `test_gameruntime` |
| `s4-pick-convention-path` | the conventional path is another | `test_gameruntime` |

### --fonts (LaunchOptions)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-flag-no-value-guard` | --fonts at the end of the line is not refused | EQUIVALENT: the value is also refused when it is empty, and a missing value reads as empty (the same doubled guard `--screenshot` has) |
| `s4-flag-empty-value-guard` | --fonts with an empty path is not refused | `test_launchoptions` |
| `s4-flag-wrong-target` | --fonts is stored as the UI screenshot's path | `test_launchoptions` |
| `s4-flag-not-in-usage` | --fonts is not in the usage text | `test_launchoptions` |

### Packaging (GamePackager)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-pack-fonts-dir` | assets/fonts is not packaged | `test_packaging` |
| `s4-pack-outside-assets-ok` | a table or face under another folder is "packaged" to the same relative place | `test_packaging` |
| `s4-pack-missing-ok` | a face file that is not there is packaged as if it were | `test_packaging` |
| `s4-pack-no-overwrite` | a table or face already copied by assets/fonts fails the package | `test_packaging` |
| `s4-pack-no-parent-dirs` | a face under a folder the tree copy did not make cannot be placed | `test_packaging` |
| `s4-pack-face-failure-ignored` | a face that could not be packaged does not fail the package | `test_packaging` |
| `s4-pack-table-failure-ignored` | a table that could not be packaged does not fail the package | `test_packaging` |
| `s4-pack-key-always` | a table at the conventional path is named in the manifest | `test_packaging` |
| `s4-pack-key-never` | a table elsewhere under assets/ is not named in the manifest (the game would not find it) | `test_packaging` |
| `s4-pack-no-faces` | the faces a table names are not copied | `test_packaging` |


## Survivors of the final run

Four survive and each is **equivalent** (no input of the program tells it from the original):

- `s4-define-order-duplicated`: a face defined again would be listed twice in the definition order, and `Files()` lists each file once and the flush skips a face already queued.
- `s4-table-no-fonts-key`: a table with no `"Fonts"` key reads that key as null, which is not an object, and the second half of the check refuses it with the same sentence.
- `s4-table-non-string-file-ok`: a number in a face's list reads as an empty name through `AsString("")`, and the empty-name check refuses it, with the same sentence.
- `s4-flag-no-value-guard`: `--fonts` at the end of the line has no value, which reads as an empty one, which is refused; the two guards are one (the same shape `--screenshot` has).

The fifth survivor of the run before this one, `s4-hook-hooked-not-cleared` (the hook's record that it is installed on a context is not cleared when the context goes away), was not
equivalent: it needed three contexts one after another at one address, and the test made two. It makes four now (`testAFaceIsRebuiltIntoANewContextAndANewContextStartsWithNone`) and the mutant,
re-run with the other two of the hook, is killed on the third context.

## The application level, through the real engine

A suite cannot start `SupersonicApp`, so the lines of `SupersonicApp.cpp` and `VulkanRenderer.cpp` that carry fonts are mutated in the tree itself by `tools/run_app_mutants.py` (it
edits the file, builds the engine, runs `tools/verify-ui-fonts.sh` and restores the file in a `finally`), and the verdict is the script's.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-app-no-table-load` | the app never loads a table | `tools/verify-ui-fonts.sh` F1 |
| `s4-app-option-ignored` | --fonts is not passed to the rule that picks the table | `tools/verify-ui-fonts.sh` F1 |
| `s4-app-manifest-ignored` | the manifest's Fonts key is not passed to the rule | `tools/verify-ui-fonts.sh` F3 |
| `s4-app-game-not-fatal` | a game that lost its fonts starts anyway | `tools/verify-ui-fonts.sh` F4 |
| `s4-app-editor-fatal` | the editor stops for a table that is not there | `tools/verify-ui-fonts.sh` F6 |
| `s4-app-missing-files-unchecked` | a face file that is not there is not looked for at startup | `tools/verify-ui-fonts.sh` F5 |
| `s4-app-no-count-line` | the table's load is not logged | `tools/verify-ui-fonts.sh` F1 |
| `s4-renderer-no-flush` | the faces are never built into the real atlas (every label falls back to the default font) | `tools/verify-ui-fonts.sh` F2 |
| `s4-renderer-flush-after-newframe` | the faces are built after the backend's own NewFrame | SURVIVED (a step on a real GPU: see below) |

## The statement-deletion sweep over `UIFonts.cpp`

`tools/sweep.py` over the whole file (lines 1-285, `test_uitext` only): 122 candidate statements, 68 of them do not build without the statement (a declaration, a `return` of a value
the function needs) and are not mutants, 42 were killed, and 12 survived. What became of the 12:

| Line | Statement | What it is |
|---|---|---|
| 80 | `if (!file) return false;` (`readFile`) | **equivalent**: a stream that failed to open reads as empty, and `!out.empty()` refuses it on the next line with the same answer |
| 135 | `break;` (the table's file loop) | **equivalent**: the face is already refused by `good = false`, the loop only stops looking at the rest of its names |
| 164 | `hookedContext() = context;` | **a defect** (a hook added to the context at every flush, which is every frame): the new `testTheShutdownHookIsAddedOnceAndNotAtEveryFlush` counts the context's hooks; mutant `s4-hook-added-every-flush` is killed |
| 170 | `face.font = nullptr;` (a new context's reset loop) | **equivalent**: the flush's own loop below assigns `face.font` of every queued face (`primary`, null when nothing built), and `Resolve` answers only for the context the faces were built into; the line keeps the invariant "a queued face holds no font" in the one place that queues it |
| 197 | `continue;` after the "cannot be read" line | **equivalent**: the empty buffer then fails `looksLikeAFont`, whose line is not said again (the path is already in `reported()`) |
| 204 | `continue;` after the "is not a font file" line | **a defect** (the file was then handed to ImGui and to stb_truetype, which reads bytes as a table directory): `testAFileThatIsNotAFontIsNeverHandedToImGui` counts the allocations of the junk file's size at ImGui's allocator, with a control that a file with a font's first bytes IS copied; `s4-flush-junk-reaches-imgui` is killed |
| 210 | `config.FontDataOwnedByAtlas = true;` | **equivalent**: `ImFontConfig` defaults to `true`; the line says what the code relies on (the mutant that sets it `false` is `s4-flush-owned-by-atlas-false`, killed) |
| 218 | `continue;` after ImGui refused a font | **equivalent**: `primary = added` with a null `added` changes nothing |
| 228 | `if (name.empty()) return nullptr;` (`Resolve`) | **equivalent**: no face can be named "" (`Define` refuses it), so the lookup finds nothing |
| 250 | `if (found == faces().end()) continue;` (`Files`) | **equivalent**: `order()` and `faces()` hold the same names (`Define` adds to both, `Reset` clears both) |
| 278 | `tablePath().clear();` (`Reset`) | **a hole in the test**: the check "Reset forgets the table" ran with no table loaded. A table is loaded first now; `s4-reset-keeps-table-path` is killed by `test_uitext` as well as by `test_packaging` |
| 281 | `++g_generation;` (`Reset`) | **a defect** (a memo of text measured in a face that is gone would be kept): the case now compares `Generation()` across `Reset`; `s4-reset-keeps-generation` is killed |

The three new mutants and the re-run of `s4-reset-keeps-table-path` are in `tools/mutants4.py` (113 in all) and `/home/user/w2-evidence/S13/mutants4d/`.

**`s4-renderer-flush-after-newframe` survives, and the survival is a finding for a real GPU, not a defect of the gate.** `FlushPending` is called at the top of `NewImGuiFrame`,
before `ImGui::NewFrame` and (in that function) before or after the backend's own `NewFrame`; a face added after the backend's NewFrame of a frame that then draws with it is the thing
the card warns about under validation. On lavapipe the order cannot be seen: the picture, the log and the exit are the same. It is item 5 of the S13 local handoff (the faces are built
into a real atlas, on a real GPU, under validation and under synchronization validation).

# S13 mutants, stage 7 (BitmapFont decodes UTF-8)

Same harness (`MUTANTS_MODULE=mutants7 python3 tools/run_mutants.py WT OUT [ids]`, mutants in `tools/mutants7.py`, patches in `patches/s7-*.patch`), one suite, `test_bitmapfont`, which needs no
device. Logs in `/home/user/w2-evidence/S13/` (`mutants7.tsv`, `mutants7b` for the three re-runs, `sweep-bitmapfont.tsv` and `sweep-bitmapfont2.tsv`).

## What the first run found

39 mutants, 36 killed, 2 that did not build (`s7-low-ignored` and `s7-high-ignored`: the variable they stop reading is then unused, which `-Werror` refuses; rewritten to keep the
variable in use, and killed) and one survivor: `s7-buildtext-skips-replacement` (a `BuildText` that draws no glyph for U+FFFD). The suite had asked `Measure` what a malformed byte is
worth and `BuildText` only about glyphs the font has; it now draws every case of the decoder's table with a font that has a glyph for U+FFFD and one that has not and counts the quads.
A mutant that hangs (a decoder that does not move past the lead byte: `byteAt(index++)` as `byteAt(index)`) was not run, since the harness has no timeout for a hang and the statement
sweep deletes whole statements, not a `++` inside one. Such a decoder would hang the suite in its first `Measure`, which ctest's 300-second `TIMEOUT` turns into a failure; the test's own
decoding loop (`DecodeAll`) stops when the index does not advance, so the cases that call the decoder directly fail and do not hang. **All 39 are killed.**

## The 39 mutants

### The decoder, one rule of table 3-7 at a time

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s7-ascii-boundary` | a stray continuation byte 0x80 is a character (U+0080), not a replacement | `test_bitmapfont` |
| `s7-c0-accepted` | an overlong two-byte form (0xC0, 0xC1) is accepted | `test_bitmapfont` |
| `s7-c2-rejected` | the lowest two-byte lead (0xC2, U+0080 to U+00BF) is refused | `test_bitmapfont` |
| `s7-df-rejected` | the highest two-byte lead (0xDF) is refused | `test_bitmapfont` |
| `s7-e0-overlong` | an overlong three-byte form (0xE0 0x80..0x9F) is accepted | `test_bitmapfont` |
| `s7-ed-surrogates` | a surrogate (0xED 0xA0..0xBF) is accepted | `test_bitmapfont` |
| `s7-ef-rejected` | the highest three-byte lead (0xEF, which holds U+FFFD itself) is refused | `test_bitmapfont` |
| `s7-f0-overlong` | an overlong four-byte form (0xF0 0x80..0x8F) is accepted | `test_bitmapfont` |
| `s7-f4-beyond` | a code point above U+10FFFF (0xF4 0x90..0xBF) is accepted | `test_bitmapfont` |
| `s7-f5-accepted` | a lead byte 0xF5 to 0xF7 starts a four-byte sequence | `test_bitmapfont` |
| `s7-lead-f4-rejected` | the highest four-byte lead (0xF4, U+100000 to U+10FFFF) is refused | `test_bitmapfont` |
| `s7-two-byte-needs-two` | a two-byte lead asks for two continuation bytes | `test_bitmapfont` |
| `s7-three-byte-needs-one` | a three-byte lead asks for one continuation byte | `test_bitmapfont` |
| `s7-four-byte-needs-two` | a four-byte lead asks for two continuation bytes | `test_bitmapfont` |
| `s7-two-byte-mask` | the payload bits of a two-byte lead are one short | `test_bitmapfont` |
| `s7-four-byte-mask` | the payload bits of a four-byte lead are one short | `test_bitmapfont` |
| `s7-shift-five` | a continuation byte is shifted in by five bits and not six | `test_bitmapfont` |
| `s7-continuation-mask` | a continuation byte contributes five bits and not six | `test_bitmapfont` |
| `s7-bad-byte-consumed` | the byte that did not fit is eaten with the sequence it broke | `test_bitmapfont` |
| `s7-truncated-no-replacement` | a sequence cut off by the end of the text is a NUL and not a replacement | `test_bitmapfont` |
| `s7-range-never-reset` | the narrow range of the FIRST continuation byte binds the later ones too | `test_bitmapfont` |
| `s7-low-ignored` | the lower bound of the first continuation byte is ignored (overlong forms) | `test_bitmapfont` |
| `s7-high-ignored` | the upper bound of the first continuation byte is ignored (surrogates, past U+10FFFF) | `test_bitmapfont` |
| `s7-replacement-value` | a malformed byte is U+FFFE | `test_bitmapfont` |
| `s7-end-guard-lost` | an index at the end of the text is read (a NUL), moves past it, and is a character | `test_bitmapfont` |
| `s7-end-guard-moves` | an index at the end is moved on | `test_bitmapfont` |

### The switch and the two loops

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s7-bytewise-ignored` | SetByteWise(true) has no effect | `test_bitmapfont` |
| `s7-bytewise-always` | the font is always byte-wise | `test_bitmapfont` |
| `s7-bytewise-sign` | a byte-wise byte above 0x7F is sign-extended to a huge glyph id | `test_bitmapfont` |
| `s7-setter-inverted` | SetByteWise stores the opposite | `test_bitmapfont` |
| `s7-default-bytewise` | a font is byte-wise until told otherwise (the change would reach no caller) | `test_bitmapfont` |
| `s7-measure-bytes` | Measure still reads bytes | `test_bitmapfont` |
| `s7-buildtext-bytes` | BuildText still reads bytes | `test_bitmapfont` |
| `s7-measure-newline-lost` | Measure no longer breaks a line at a newline | `test_bitmapfont` |
| `s7-buildtext-newline-lost` | BuildText no longer breaks a line at a newline | `test_bitmapfont` |
| `s7-measure-skips-replacement` | Measure gives a malformed byte no width even when the font has a glyph for U+FFFD | `test_bitmapfont` |
| `s7-buildtext-skips-replacement` | BuildText draws no glyph for U+FFFD | `test_bitmapfont` (SURVIVED the first run: only `Measure` was asked about U+FFFD; `BuildText` is asked now) |
| `s7-measure-ascii-only` | Measure knows no glyph above U+00FF | `test_bitmapfont` |
| `s7-buildtext-ascii-only` | BuildText knows no glyph above U+00FF | `test_bitmapfont` |


Mutants that would have been equivalent, and so were not written: the payload mask of a three-byte lead as `0x1F` (no three-byte lead has bit 4), a continuation byte masked with `0x7F`
(bit 6 of 0x80..0xBF is zero), and a decoder with no "cut off" check (`text[size]` of a `std::string` is a NUL, which is not a continuation byte, so it comes back the same way).

## The statement-deletion sweep over the decoder and the two loops

`tools/sweep.py` over `BitmapFont.cpp` lines 196-345 (the decoder, `Measure`, `BuildText`): 79 candidates, 35 killed, 37 do not build, and 7 survived at first (the lines below), which are
lines of `Measure` and `BuildText` S13 did not write but now sits next to. A second sweep over 250-340 after the new cases: 51 candidates, 25 killed, 24 do not build, **2 survive, both
equivalent and both pre-existing**.

| Line | Statement | What it is |
|---|---|---|
| 250, 273 | `if (!IsLoaded()) return ...;` (`Measure`, `BuildText`) | **equivalent**: an unloaded font has a line height of 0 and no glyph, so the loop makes the same `(0, 0)` and the same `false` without the guard |
| 261, 287 | the `continue;` after a newline (`Measure`, `BuildText`) | **a hole in the tests, now covered**: a font that has a glyph for the newline (some BMFont writers describe one) was never tried; `testAMalformedByteIsOneReplacementPerMaximalSubpart` loads one and requires a newline to break the line and never to advance the pen |
| 272 | `out.clear();` (`BuildText`) | **a hole, now covered**: the case builds into a mesh that already holds a text |
| 285 | `pen = 0.0f;` after a newline (`BuildText`) | **a hole, now covered**: the second line's left edge is required to be 0 |
| 333 | `out.computeTangents();` | **a hole, now covered**: the handedness of a quad of text (-1: texture v runs down the page, y runs up) is required, which the default tangent is not |
