# S31 mutants: asset hot reload

Made on `wave4/b` (19 December 2026) against the code of the closing commits. GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, in the main tree (`build-check/release`), with the harness in [`tools/mut.py`](tools/mut.py): it applies one mutant to a source file, rebuilds what the file feeds, runs `test_assetwatcher` (and, for a mutant that survives it, `test_gameruntime` and `test_simdriver` built with the mutant too), records the verdict, and puts the file back byte for byte. Every patch is in [`patches/`](patches/) (`git apply` against the tip it was made on), the specs that made them are in [`tools/specs2.json`](tools/specs2.json), `specs3.json` and `specs4.json`, and the logs are on the cloud box in `/home/user/w4-evidence/S31/` (not in git).

**Everything from here to the review pass at the foot is the state at the first closing tip.** The review pass that followed (sixteen findings, twelve commits) has its own sections at the foot: [its mutants](#the-review-pass-s31-19-december-2026-after-the-first-closing) (58, `r01` to `r74` and `w01` to `w10`) and [its statement sweep](#the-statement-sweep-of-the-review-pass) (172 statements); the totals in this paragraph and the next do not include them.

**Two kinds of mutant.** (1) *Hand-made*: one meaningful change to the new code (a rule dropped, a comparison turned, an ordering swapped), 89 of them in several rounds, of which the table below is the last verdict of each (one, m03, is a spec that did not compile, and was made again as m03b). (2) *Statement sweep*: every whole statement of the new code deleted in turn (228 of them, [the second table](#the-statement-sweep)), so that nothing is only there for show. A statement whose deletion does not compile (an unused parameter under `-Werror`, a declaration something else reads) is counted as held by the compiler, and where deleting it would have changed behaviour a replacement mutant (`(void)x;` in its place) was made by hand (m100 to m111).

**Totals (hand-made):** 1 does not build, 85 killed, 3 survived. The one that does not build is m03, made again as m03b (killed); of the three survivors, m21b and m64 are argued equivalent below, and m90 is a link artefact of the quick build whose rebuilt-everywhere twin m90c is killed (see the harness note). **No survivor is unexplained.**

**How the rounds went, because the survivors are the point.** Round 1 (56 mutants, the tip of step 4): 36 killed by the suite, 7 survived (m02 back-off ceiling, m08 `Acknowledge` leaving a change pending, m10 a success not ending a back-off, m29 the `scene` suffix of the lint, m52 a failed save announced, m40 and m64 equivalent), 2 did not build. Each survivor was given a case (`testABackOffNeverPassesTheCeilingOrUndercutsTheInterval`, `testAcknowledgeForgetsWhatTheChangeWasPendingOn`, `testASuccessEndsABackOff`, `testTheLintReadsEverySuffixItClaimsAndNoOther`, the failing-`Save` case of `testASceneSaveIsNotReadBackAsAnEdit`) and the round was run again from the start (round 2, 75 mutants, with the pure functions made public so that their bits can be held). Round 2 left three: m85 (a slot given back that held a map: a case added), m90 (which was only an artefact of how a header-only mutant is linked: re-run with everything rebuilt, round 3, it is killed) and m21b (equivalent, argued below). A statement sweep followed (228 statements), which left 18 alive: seven argued equivalent below and eleven given cases; replacement mutants for the statements the compiler would not let be deleted (m100 to m111) found three more alive (the default stat's write time, the default listing's extension filter and its regular-file filter), which got cases too. Every mutant of the table was run last against the final suite.

**A defect of the harness found at the closing, and what it changed.** The header mutants of round 2 (m60 to m80: the pacer and `EnvironmentSlots`) and the header half of the statement sweep were run in the same session as the .cpp mutants before them, and a header mutant is linked against the library AS IT STANDS. After a .cpp mutant the harness puts the source back and leaves the mutated object in the library until the next build, so the header mutants m60 to m80 were linked against m52's library (a failed `Save` announced) and each failed `test_assetwatcher.cpp:1431` (m52's check) for that reason as well as its own: every row's first failing check read "nor does a Save that failed", and **m64 was reported killed by m52 alone**. The other rows had a failure of their own beside it, and were not false kills, but a reader could not tell. The harness now runs `ninja SupersonicCore` before every header mutant (`clean_library`), the unmutated baseline (462 checks, 0 failures) is checked first, and round 6 ([`tools/specs6.json`](tools/specs6.json), [`tools/hdrrerun.sh`](tools/hdrrerun.sh)) ran m60 to m64 and m70 to m80 again, and the thirteen header statements of the sweep that had been killed, on the clean library and the final suite: every one was killed again by checks of its own, with the same or fewer failures (m60 4, m61 3, m62 3, m63 1, m70 2, m71 2, m72 2, m73 1, m74 5, m75 1, m76 2, m77 1, m78 1, m79 4, m80 2), and **m64 SURVIVED, which is its true verdict** (equivalent, argued below). The same defect hit m85 of round 3, which was run after m03b: its first failing check is m03b's, and it has a failure of its own at `test_assetwatcher.cpp:1480` (the slot given back that held a map), so it stands. The .cpp mutants and the .cpp half of the sweep are not affected: the next .cpp build rebuilds the previous mutant's object, because its source is newer.

| Mutant | File | What it breaks | Verdict | History | First failing check |
|---|---|---|---|---|---|
| `m01-lattice-lost` | `core/AssetWatcher.cpp` | nextRegular returns now + interval: a path drifts to the frame its last look fell on, and a hitch re-synchronises every path | **KILLED** | killed (round 2) | the next place after a look soon after the last |
| `m02-backoff-uncapped` | `core/AssetWatcher.cpp` | back-off has no ceiling when the ceiling is not a power-of-two multiple of the interval | **KILLED** | killed (round 2) | a ceiling between two doublings is where it stops |
| `m02b-backoff-ceiling-is-maxbackoff` | `core/AssetWatcher.cpp` | a ceiling under the interval undercuts the interval (a path waits less than one look) | **KILLED** | killed (round 2) | a ceiling under the interval is the interval |
| `m03-backoff-additive` | `core/AssetWatcher.cpp` | back-off grows by one interval a failure, not by doubling | **DOES NOT BUILD** | does not build (round 2) |  |
| `m03b-backoff-additive` | `core/AssetWatcher.cpp` | back-off grows by one interval a failure, not by doubling | **KILLED** | killed (round 3) | failures 2: 0.750000 |
| `m04-first-sighting-fires` | `core/AssetWatcher.cpp` | no settle: a changed stat fires on the look that sees it (the old watcher) | **KILLED** | killed (round 2) | got 1, expected 6 |
| `m05-zero-size-settles` | `core/AssetWatcher.cpp` | a file of no bytes that holds still counts as settled | **KILLED** | killed (round 2) | a file of no bytes is never settled, however long it stays that way |
| `m06-revert-not-cancelled` | `core/AssetWatcher.cpp` | a file that went back to what it was is still reloaded | **KILLED** | killed (round 2) | got 1, expected 0 |
| `m07-callbacks-unsorted` | `core/AssetWatcher.cpp` | callbacks fire in the hash table's order, not the path order | **KILLED** | killed (round 2) | one poll's callbacks are in path order |
| `m08-acknowledge-keeps-pending` | `core/AssetWatcher.cpp` | Acknowledge leaves a pending change pending: the engine's own write is read back as an edit | **KILLED** | killed (round 2) | the first look at a new change fires nothing |
| `m09-stagger-collapsed` | `core/AssetWatcher.cpp` | every path lands on one of two phases: 500 stats on one frame in sixteen | **KILLED** | killed (round 2) | the first is the golden fraction itself |
| `m10-failures-stick` | `core/AssetWatcher.cpp` | a success does not reset the back-off | **KILLED** | killed (round 2) | looked at again after it went: 3 |
| `m100-phase-always-zero` | `core/AssetWatcher.cpp` | every path starts at the same place in the interval | **KILLED** | killed (round 4) | the first is the golden fraction itself |
| `m101-write-time-dropped` | `core/AssetWatcher.cpp` | the default stat reads no write time: a file edited to the same size is never seen | **KILLED** | survived (round 4) then killed (round 5) | a file of the same length with a later time was seen to change: 0 |
| `m102-size-dropped` | `core/AssetWatcher.cpp` | the default stat reads no size: no file ever settles (a size of 0 never does) | **KILLED** | killed (round 4) | while an edit made by somebody else still fires |
| `m103-extension-ignored` | `core/AssetWatcher.cpp` | a watched folder watches every file it holds, whatever its extension | **KILLED** | survived (round 4) then killed (round 5) | got 10, expected 8 |
| `m104-folders-listed` | `core/AssetWatcher.cpp` | a folder named x.prefab is listed as a file | **KILLED** | survived (round 4) then killed (round 5) | got 9, expected 8 |
| `m105-moved-folder-not-listed` | `core/AssetWatcher.cpp` | a folder whose time moved is not listed again: a new prefab is never found | **KILLED** | killed (round 4) | listed when it came back: 0 |
| `m106-playing-not-read` | `core/AssetReload.cpp` | the open scene is replaced under a playing game | **KILLED** | killed (round 4) | while it is playing: never under the player |
| `m107-dirty-not-read` | `core/AssetReload.cpp` | the open scene is replaced over unsaved edits | **KILLED** | killed (round 4) | with unsaved edits: keep them, and say the file changed |
| `m108-forget-does-nothing` | `core/AssetWatcher.cpp` | Forget leaves the path watched | **KILLED** | killed (round 4) | got 1, expected 0 |
| `m109-rows-not-listed` | `core/AssetRefs.cpp` | no row covers its field: the lint reports every row's field as unlisted | **KILLED** | killed (round 4) | a stale exemption is named: |
| `m11-directory-time-ignored` | `core/AssetWatcher.cpp` | a watched folder is listed again only when it reappears, never when its time moves | **KILLED** | killed (round 2) | got 1, expected 2 |
| `m110-clips-not-visited` | `core/AssetRefs.cpp` | a cue's clips are never named | **KILLED** | killed (round 4) | AudioSourceComponent.cue->clips reaches both clips of the cue |
| `m111-stat-always-succeeds` | `core/AssetWatcher.cpp` | every stat succeeds with the same answer: nothing ever changes, and nothing ever fails | **KILLED** | killed (round 4) | the change is looked at |
| `m12-every-path-every-poll` | `core/AssetWatcher.cpp` | every path is stat'ed on every poll (the cost model is gone) | **KILLED** | killed (round 2) | nothing is looked at in the first interval: 16000 |
| `m13-startup-reload` | `core/AssetWatcher.cpp` | a path already on disk is read as a new file at its first look | **KILLED** | killed (round 2) | per frame 61 to 126, expected 61 to 64 |
| `m14-total-stats-not-counted` | `core/AssetWatcher.cpp` | TotalStats counts nothing | **KILLED** | killed (round 2) | got 0, expected 1000 |
| `m15-poll-stats-not-reset` | `core/AssetWatcher.cpp` | LastPollStats accumulates across polls | **KILLED** | killed (round 2) | per frame 62 to 11000, expected 61 to 64 |
| `m16-serial-not-advanced` | `core/AssetWatcher.cpp` | every path gets the 0th phase: the stagger is lost and every look of every path falls on one frame | **KILLED** | killed (round 2) | nothing is looked at in the first interval: 1000 |
| `m17-backoff-zero-guard-lost` | `core/AssetWatcher.cpp` | an interval of 0 loops once per recorded failure (four billion turns) on the frame | **KILLED** | killed (round 2) | an interval of 0 is not a loop of four billion turns: it took 3.011946 s |
| `m18-nextregular-rounding-guard-lost` | `core/AssetWatcher.cpp` | a rounded quotient lands the next look ON now: the same path is looked at twice in a frame | **KILLED** | killed (round 2) | the place after 160.584470 is after it, and no more than an interval on: 160.584470 |
| `m19-nextregular-zero-interval` | `core/AssetWatcher.cpp` | an interval of 0 divides by zero: the look is at NaN, never due | **KILLED** | killed (round 2) | an interval of 0 or less is a look at every poll |
| `m20-derived-not-watched` | `core/AssetRefs.cpp` | a cue's clips are not watched | **KILLED** | killed (round 2) | a cue and its clips are watched |
| `m21-meta-for-every-kind` | `core/AssetRefs.cpp` | a mesh's sidecar is watched too | **KILLED** | killed (round 2) | a mesh, a sound, a material and an HDRI have none that is read |
| `m21b-nextregular-floor-to-ceil` | `core/AssetWatcher.cpp` | a look exactly on a place is followed by the same place | **SURVIVED, argued equivalent** | survived (round 2) |  |
| `m22-meta-always` | `core/AssetRefs.cpp` | the sidecar is watched in a packaged game | **KILLED** | killed (round 2) | got 39, expected 24 |
| `m23-overlay-always` | `core/AssetRefs.cpp` | the 730 lightmaps are watched whatever the manifest says | **KILLED** | killed (round 2) | the overlay is not, by default |
| `m24-skin-rule-lost` | `core/AssetRefs.cpp` | the lint no longer reads every member of UIStateSkin | **KILLED** | killed (round 2) | every member of UIStateSkin is a picture, whatever it is called: |
| `m25-plural-rule-lost` | `core/AssetRefs.cpp` | the lint misses extraTextures-style plurals | **KILLED** | killed (round 2) | the three string types are read: |
| `m26-stale-row-unreported` | `core/AssetRefs.cpp` | a row naming a deleted field is not reported | **KILLED** | killed (round 2) | a stale row is named: |
| `m27-stale-exemption-unreported` | `core/AssetRefs.cpp` | an exemption naming a deleted field is not reported | **KILLED** | killed (round 2) | a stale exemption is named: |
| `m28-exemptions-ignored` | `core/AssetRefs.cpp` | every exempt member is reported as unlisted | **KILLED** | killed (round 2) | a planted path field is named: |
| `m29-hdri-suffix-lost` | `core/AssetRefs.cpp` | a member ending in "scene" is no longer taken for a path (the open scene) | **KILLED** | killed (round 2) | a member ending in Scene is read: |
| `m30-bulk-gate-lost` | `core/AssetRefs.cpp` | the overlay is visited and collected whatever is asked | **KILLED** | killed (round 2) | the default leaves out the Bulk tier and the derived rows |
| `m31-derived-gate-lost` | `core/AssetRefs.cpp` | the derived row is visited by every caller | **KILLED** | killed (round 2) | the default leaves out the Bulk tier and the derived rows |
| `m40b-outcome-last-wins` | `core/AssetReload.cpp` | the mesh answer replaces the texture answer instead of joining it: a path both held reads as not held | **KILLED** | killed (round 2) | a path only the texture holds still reloads |
| `m41-meta-falls-through` | `core/AssetReload.cpp` | a .meta path also reloads meshes, materials and the rest | **KILLED** | killed (round 2) | a sidecar reaches the texture and the UI image of the picture beside it, and nobody else |
| `m42-mesh-before-texture` | `core/AssetReload.cpp` | two owners swap places | **KILLED** | killed (round 2) | every owner is told, in the order the engine always told them, and the prefab cache last |
| `m43-meta-write-read-back` | `core/AssetReload.cpp` | the engine's own .meta write is read back as an edit | **KILLED** | killed (round 2) | and the sidecar it wrote is not read back as somebody else's edit |
| `m44-dirty-before-playing` | `core/AssetReload.cpp` | a playing, dirty scene is reported as edited | **KILLED** | killed (round 2) | playing beats edited: the edits are the play snapshot's business, not a prompt |
| `m45-scene-path-compared-raw` | `core/AssetReload.cpp` | ./a.scene and a.scene (or backslashes) are two scenes | **KILLED** | killed (round 2) | a leading ./ is the same file |
| `m46-empty-current-reloads` | `core/AssetReload.cpp` | an unnamed scene reloads on any empty path | **KILLED** | killed (round 2) | an empty path is not a change |
| `m47-prefab-cache-kept` | `core/AssetReload.cpp` | an edited prefab is instantiated from the cached copy | **KILLED** | killed (round 2) | every owner is told, in the order the engine always told them, and the prefab cache last |
| `m48-editor-not-told` | `core/AssetReload.cpp` | the editor is not told what changed | **KILLED** | killed (round 2) | every owner is told, in the order the engine always told them, and the prefab cache last |
| `m49-meta-suffix-boundary` | `core/AssetReload.cpp` | a file named exactly ".meta" is a sidecar of nothing | **KILLED** | killed (round 2) | nor is a name that only looks like one, or a bare .meta with nothing in front of it |
| `m50-save-not-announced` | `core/SceneManager.cpp` | a Save is read back as an outside edit | **KILLED** | killed (round 2) | a save tells the hook the path it wrote |
| `m51-saveas-not-announced` | `core/SceneManager.cpp` | a SaveAs is read back as an outside edit | **KILLED** | killed (round 2) | Save As tells it the path it was given |
| `m52-failed-save-announced` | `core/SceneManager.cpp` | a failed save tells the watcher to forget what is on disk | **KILLED** | killed (round 2) | nor does a Save that failed |
| `m60-pacer-period-nine` | `core/AssetWatcher.hpp` | the sweep runs every ninth frame | **KILLED** | killed (round 2, stale library) then killed (round 6) | S........S........S. |
| `m61-pacer-request-ignored` | `core/AssetWatcher.hpp` | a scene load does not ask for a sweep | **KILLED** | killed (round 2, stale library) then killed (round 6) | ...S...... |
| `m62-pacer-count-not-reset` | `core/AssetWatcher.hpp` | after the first sweep every frame is a sweep | **KILLED** | killed (round 2, stale library) then killed (round 6) | S.......SSSSSSSSSSSS |
| `m63-pacer-first-not-due` | `core/AssetWatcher.hpp` | the first frame does not sweep | **KILLED** | killed (round 2, stale library) then killed (round 6) | .......S.......S.... |
| `m64-pacer-zero-period` | `core/AssetWatcher.hpp` | a period of 0 is not read as 1 (argued equivalent: ++since >= 0 is always true) | **SURVIVED, argued equivalent** | killed (round 2, stale library) then survived (round 6) |  |
| `m70-slots-ignore-stale` | `renderer/EnvironmentSlots.hpp` | an invalidated slot is not built again | **KILLED** | killed (round 2, stale library) then killed (round 6) | exactly those want it, for the same path and intensity as before |
| `m71-slots-ignore-intensity` | `renderer/EnvironmentSlots.hpp` | an intensity change does not rebuild | **KILLED** | killed (round 2, stale library) then killed (round 6) | a fresh set builds slot 0 on the first frame (the constant cube a scene with no HDRI is lit by), as it always did |
| `m72-record-keeps-stale` | `renderer/EnvironmentSlots.hpp` | a rebuilt slot stays stale for ever (a reload every frame) | **KILLED** | killed (round 2, stale library) then killed (round 6) | building it again ends the question |
| `m73-invalidate-empty-path` | `renderer/EnvironmentSlots.hpp` | an empty path invalidates every empty slot | **KILLED** | killed (round 2, stale library) then killed (round 6) | an empty path names no file: a slot holding no HDRI is not stale |
| `m74-invalidate-every-slot` | `renderer/EnvironmentSlots.hpp` | every slot is invalidated by any path | **KILLED** | killed (round 2, stale library) then killed (round 6) | two slots were built from a.hdr |
| `m75-invalidate-drops-the-map` | `renderer/EnvironmentSlots.hpp` | the old cubes stop lighting while the new ones are made | **KILLED** | killed (round 2, stale library) then killed (round 6) | the old cubes go on lighting until the new ones are ready: the mask does not move |
| `m76-invalidate-count-lost` | `renderer/EnvironmentSlots.hpp` | Invalidate answers 0 | **KILLED** | killed (round 2, stale library) then killed (round 6) | two slots were built from a.hdr |
| `m77-clear-keeps-stale` | `renderer/EnvironmentSlots.hpp` | a slot given back stays stale | **KILLED** | killed (round 2, stale library) then killed (round 6) | a slot given back holds nothing, stale or not |
| `m78-needs-clearing-map-only` | `renderer/EnvironmentSlots.hpp` | a slot whose file failed to load is not given back | **KILLED** | killed (round 2, stale library) then killed (round 6) | a slot that holds a name needs clearing though it holds no map |
| `m79-mask-collapsed` | `renderer/EnvironmentSlots.hpp` | the mask cannot tell which slot has a map | **KILLED** | killed (round 2, stale library) then killed (round 6) | the mask is one bit a slot holding a map |
| `m80-clear-intensity` | `renderer/EnvironmentSlots.hpp` | a cleared slot remembers an intensity no scene asks for | **KILLED** | killed (round 2, stale library) then killed (round 6) | a slot given back holds nothing, stale or not |
| `m81-record-forgets-path` | `renderer/EnvironmentSlots.hpp` | Record keeps no path: the slot is always wanted again | **KILLED** | killed (round 2) | and each slot answers what it holds |
| `m82-record-forgets-intensity` | `renderer/EnvironmentSlots.hpp` | Record keeps no intensity: a slot built at 2.0 is wanted again at every look | **KILLED** | killed (round 2) | a slot built from what is asked is not built again |
| `m83-record-forgets-map` | `renderer/EnvironmentSlots.hpp` | Record keeps no map flag: the shader mask never shows the slot | **KILLED** | killed (round 2) | the mask is one bit a slot holding a map |
| `m84-clear-keeps-path` | `renderer/EnvironmentSlots.hpp` | Clear keeps the path: a slot given back is still asked about, and NeedsClearing stays true | **KILLED** | killed (round 2) | a slot given back holds nothing, stale or not |
| `m85-clear-keeps-map` | `renderer/EnvironmentSlots.hpp` | Clear keeps the map flag: the mask shows a slot nobody holds | **KILLED** | survived (round 2) then killed (round 3) | failures 2: 0.750000 |
| `m90-default-texture-true` | `core/AssetReload.hpp` | the default of InvalidateTexture says it held something: a game that overrides none of the others reads every edit as reloaded | **SURVIVED (quick-link artefact; m90c is KILLED)** | survived (round 2) |  |
| `m90c-default-texture-true-built-everywhere` | `core/AssetReload.hpp` | the default of InvalidateTexture says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 3) | and a target that overrides none reloads nothing |
| `m91-default-mesh-true` | `core/AssetReload.hpp` | the default of InvalidateMesh says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m92-default-uiimage-true` | `core/AssetReload.hpp` | the default of InvalidateUIImage says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m93-default-environment-true` | `core/AssetReload.hpp` | the default of InvalidateEnvironment says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m94-default-material-true` | `core/AssetReload.hpp` | the default of ReloadMaterial says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m95-default-animation-true` | `core/AssetReload.hpp` | the default of ReloadAnimation says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m96-default-audio-true` | `core/AssetReload.hpp` | the default of ReloadAudio says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |
| `m97-default-hull-true` | `core/AssetReload.hpp` | the default of InvalidateHull says it held something: a game that overrides none of the others reads every edit as reloaded | **KILLED** | killed (round 2) | and a target that overrides none reloads nothing |

### Survivors argued equivalent

- `m21b-nextregular-floor-to-ceil`: floor(q)+1 and ceil(q) differ only where q is an exact integer, and there `next <= now` adds an interval: the two schedule times then differ by one unit in the last place (about 1e-14 s), which no frame can see; pinning the last bit would pin the platform's rounding, not the cost model.
- `m64-pacer-zero-period`: with a period of 0 the pre-increment makes `++m_since >= 0` true every call, which is the period-1 pacer: the mutant is the guard it removes.
- `m90-default-texture-true`: NOT equivalent: a link artefact of the harness. The quick build of a header mutant links against the library, which holds a weak inline copy of the default; the same mutant built everywhere is m90c, KILLED (the harness note says why).
- `m40-outcome-last-wins`: the statement is the first of the nine and `reloaded` starts false, so `=` and `|=` agree there; the same mutation on the second statement is m40b, killed.

(`m64` is also in the table above as SURVIVED. `m40` does not appear in the table: it was replaced by `m40b`, the same mutation on the mesh statement.)

### A harness note

A mutant of a header (`AssetWatcher.hpp`, `AssetReload.hpp`, `EnvironmentSlots.hpp`) is first built into the test object alone and linked against the library of the tree, which is quick and, for a header whose inline functions the library also holds a weak copy of, can hide a mutant: m90 (the default of `Targets::InvalidateTexture`) survived that way and was killed when the whole tree was rebuilt with it (m90c). A header mutant that survives the quick build is therefore always rebuilt everywhere and run again (the harness does it for the three suites); and the library is rebuilt clean before every header mutant (above). The tree is left rebuilt and unmutated at the end of a run (`ninja`), and a suite run in it afterwards reports 462 checks and 0 failures.

### What no suite holds, and what holds it instead

The statements of `SupersonicApp.cpp` that wire the watcher to the real owners (the `ReloadTargets` overrides, the sweep's trigger, the editor's open-scene watch and its status line, the saved hook's registration, the zone) are not in the sweep: no suite can construct a `SupersonicApp`. They are held by the live runs of the hand-off (V1 to V9), by the hash-neutral windowed run (the touched-file recordings equal the pins) and by `AssetReload::Dispatch` and `DecideOpenSceneChange`, which they call and which the cases above hold. `VulkanRenderer::InvalidateEnvironment`'s own statements are held by `test_device` (it needs a device and is not in this harness, which runs `test_assetwatcher`, `test_gameruntime` and `test_simdriver`): a stub that returns false failed it first (3 failures, `step4-device-red-run.log`).

## The statement sweep

Each row is one whole statement (a line, or several lines of one statement) deleted from the code at the closing commits. **KILLED** by the suite; **KILLED (hang)**: the mutant never returned and was ended by the harness after the time limit (a scanner whose loop no longer advances: the suite would be ended by its own 300-second `TIMEOUT` in `ctest`); **NOT BUILT**: the compiler refuses it (an unused name under `-Werror`, a declaration, a missing return) and so holds the statement; **EQUIVALENT**: alive, and argued below.

### `AssetRefs.cpp` (84 statements)

| Lines | Statement | Verdict |
|---|---|---|
| 65-73 | `{"AudioSourceComponent", "finishedFile", "runtime: a copy of soundFile once it has played to its end; not serialised,...` | NOT BUILT |
| 74-74 | `if (row.tier == AssetTier::Bulk && !options.bulk) return false;` | KILLED |
| 75-75 | `return true;` | NOT BUILT |
| 91-91 | `return "?";` | NOT BUILT |
| 101-101 | `size_t index = 0;` | NOT BUILT |
| 122-126 | `SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT) #undef SUPERSONIC_VISIT      // The derived row: each cue source's cu...` | NOT BUILT |
| 129-129 | `if (source.cue.empty()) continue;` | KILLED after a case was added |
| 131-131 | `if (!cue) continue;` | KILLED after a case was added |
| 133-133 | `if (!clip.path.empty()) fn(AssetRef{clipsRow, entity, clip.path});` | NOT BUILT |
| 140-140 | `size_t index = 0;` | NOT BUILT |
| 162-168 | `SUPERSONIC_ASSET_CONTEXT_ROWS(SUPERSONIC_VISIT) #undef SUPERSONIC_VISIT     // The derived row has no visit here: it ...` | NOT BUILT |
| 169-169 | `ForEach(registry, [&](const AssetRef& ref) { out.push_back({ref.path, &ref.row, ref.entity}); }, options);` | NOT BUILT |
| 170-170 | `return out;` | NOT BUILT |
| 174-174 | `size_t named = 0;` | NOT BUILT |
| 175-175 | `AssetRefOptions options;` | NOT BUILT |
| 176-176 | `options.bulk = policy.bulk;` | KILLED |
| 177-177 | `options.derived = true;` | KILLED |
| 179-179 | `watcher.Watch(ref.path);` | KILLED |
| 180-180 | `++named;` | KILLED |
| 182-182 | `watcher.Watch(AssetDatabase::MetaPathFor(ref.path));` | KILLED |
| 185-185 | `return named;` | NOT BUILT |
| 193-193 | `std::string header;` | NOT BUILT |
| 194-194 | `std::string structName;` | NOT BUILT |
| 195-195 | `std::string name;` | NOT BUILT |
| 196-196 | `std::string type;` | NOT BUILT |
| 202-202 | `if (lower.size() >= s.size() && lower.compare(lower.size() - s.size(), s.size(), s) == 0) return true;` | NOT BUILT |
| 204-204 | `return false;` | NOT BUILT |
| 209-209 | `std::string out;` | NOT BUILT |
| 210-210 | `out.reserve(text.size());` | EQUIVALENT: `reserve` is a capacity hint |
| 211-211 | `size_t i = 0;` | NOT BUILT |
| 212-212 | `bool lineStart = true;` | NOT BUILT |
| 215-215 | `while (i < text.size() && text[i] != '\n') ++i;` | KILLED (hang) |
| 218-218 | `if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n') lineStart = false;` | KILLED after a case was added |
| 219-219 | `if (text[i] == '\n') lineStart = true;` | KILLED after a case was added |
| 221-221 | `while (i < text.size() && text[i] != '\n') ++i;` | KILLED (hang) |
| 223-223 | `i += 2;` | KILLED after a case was added |
| 224-224 | `while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) ++i;` | KILLED after a case was added |
| 225-225 | `i += 2;` | KILLED after a case was added |
| 227-227 | `out.push_back(text[i++]);` | KILLED |
| 230-230 | `return out;` | NOT BUILT |
| 244-244 | `std::vector<Member> members;` | NOT BUILT |
| 245-246 | `std::vector<std::string> scopes;   // "" for a scope that is not a struct     std::string statement;` | NOT BUILT |
| 247-247 | `size_t i = 0;` | NOT BUILT |
| 251-251 | `size_t j = i + 1;` | NOT BUILT |
| 252-252 | `while (j < text.size() && text[j] != '"') j += (text[j] == '\\') ? 2 : 1;` | KILLED |
| 253-253 | `statement += "\"\"";` | EQUIVALENT: a string literal is replaced by `""` in the statement; the declaration regex accepts an initialiser of any text, and the literal's contents (a `;`, a `{`) were already skipped by the loop above, so the replacement is never read |
| 254-254 | `i = j + 1;` | KILLED |
| 258-258 | `std::smatch match;` | NOT BUILT |
| 259-259 | `statement = std::regex_replace(statement, accessSpecifier, "");` | KILLED after a case was added |
| 262-262 | `int depth = 1;` | NOT BUILT |
| 263-263 | `size_t j = i + 1;` | NOT BUILT |
| 265-266 | `if (text[j] == '{') ++depth;                     else if (text[j] == '}') --depth;` | KILLED |
| 267-267 | `++j;` | KILLED |
| 269-269 | `i = j;` | KILLED (hang) |
| 272-272 | `std::smatch head;` | NOT BUILT |
| 274-274 | `scopes.push_back(!isEnum && std::regex_search(statement, head, structHead) ? head[1].str() : std::string());` | NOT BUILT |
| 275-275 | `statement.clear();` | KILLED |
| 276-276 | `++i;` | KILLED (hang) |
| 280-280 | `if (!scopes.empty()) scopes.pop_back();` | KILLED |
| 281-281 | `statement.clear();` | EQUIVALENT: what is left in `statement` at a `}` is the text of an enum list or an initialiser, which is always followed by a declarator and a `;` that ends and clears it before the next member: no well-formed header reads the leftover |
| 282-282 | `++i;` | KILLED (hang) |
| 286-286 | `std::smatch match;` | NOT BUILT |
| 287-287 | `statement = std::regex_replace(statement, accessSpecifier, "");` | KILLED after a case was added |
| 288-292 | `if (!scopes.empty() && !scopes.back().empty() && std::regex_match(statement, match, declaration) &&                 !...` | KILLED |
| 293-293 | `++i;` | KILLED (hang) |
| 296-296 | `statement.push_back(c);` | KILLED |
| 297-297 | `++i;` | KILLED (hang) |
| 299-299 | `return members;` | NOT BUILT |
| 303-303 | `if (member.structName == "UIStateSkin") return true;` | KILLED |
| 304-304 | `std::string lower = member.name;` | NOT BUILT |
| 305-305 | `std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolowe...` | KILLED |
| 308-308 | `if (endsWithOneOf(lower, suffixes)) return true;` | KILLED |
| 309-309 | `if (lower.size() > 2 && lower.compare(lower.size() - 2, 2, "es") == 0 && endsWithOneOf(lower.substr(0, lower.size() -...` | KILLED |
| 310-310 | `return lower.size() > 1 && lower.back() == 's' && endsWithOneOf(lower.substr(0, lower.size() - 1), suffixes);` | NOT BUILT |
| 316-316 | `return FindDrift(headers, Table(), Exemptions());` | NOT BUILT |
| 321-321 | `std::vector<std::string> problems;` | NOT BUILT |
| 322-323 | `std::set<std::pair<std::string, std::string>> declared;   // every string-like member of every header, listed or not ...` | NOT BUILT |
| 325-325 | `if (row.declaredStruct[0] != '\0') listed.insert({row.declaredStruct, row.declaredField});` | NOT BUILT |
| 327-327 | `for (const AssetRefExemption& exemption : exemptions) listed.insert({exemption.declaredStruct, exemption.declaredFiel...` | KILLED |
| 331-331 | `declared.insert({member.structName, member.name});` | KILLED |
| 333-334 | `problems.push_back(member.header + ": " + member.structName + "::" + member.name + " (" + member.type +              ...` | KILLED |
| 340-340 | `problems.push_back(std::string("AssetRefs::Table names ") + row.declaredStruct + "::" + row.declaredField + " and no ...` | KILLED |
| 345-346 | `problems.push_back(std::string("the exemption list names ") + exemption.declaredStruct + "::" + exemption.declaredFie...` | KILLED |
| 349-349 | `return problems;` | NOT BUILT |

AssetRefs.cpp: 3 EQUIVALENT, 31 KILLED, 9 KILLED after a case was added, 41 NOT BUILT

### `AssetReload.cpp` (23 statements)

| Lines | Statement | Verdict |
|---|---|---|
| 12-12 | `return path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;` | NOT BUILT |
| 16-16 | `Outcome outcome;` | NOT BUILT |
| 19-19 | `outcome.reloaded /= targets.InvalidateTexture(asset);` | KILLED |
| 20-20 | `outcome.reloaded /= targets.InvalidateUIImage(asset);` | KILLED |
| 21-21 | `return outcome;` | KILLED |
| 24-24 | `targets.NotifyEditor(path);` | KILLED |
| 25-25 | `outcome.reloaded /= targets.InvalidateTexture(path);` | KILLED |
| 26-26 | `outcome.reloaded /= targets.InvalidateMesh("file:" + path);` | KILLED |
| 27-27 | `outcome.reloaded /= targets.InvalidateUIImage(path);` | KILLED |
| 28-28 | `outcome.reloaded /= targets.InvalidateEnvironment(path);` | KILLED |
| 29-29 | `outcome.reloaded /= targets.ReloadMaterial(path);` | KILLED |
| 30-30 | `outcome.reloaded /= targets.ReloadAnimation(path);` | KILLED |
| 31-31 | `outcome.reloaded /= targets.ReloadAudio(path);` | KILLED |
| 32-32 | `outcome.reloaded /= targets.InvalidateHull(path);` | KILLED |
| 33-33 | `targets.ClearPrefabCache();` | KILLED |
| 34-34 | `return outcome;` | NOT BUILT |
| 41-41 | `if (reload) reload(picture);` | KILLED |
| 42-42 | `watcher.Acknowledge(AssetDatabase::MetaPathFor(picture));` | KILLED |
| 49-49 | `if (currentPath.empty() // changedPath.empty()) return OpenSceneChange::Ignore;` | KILLED |
| 50-50 | `if (AssetDatabase::NormalisePath(changedPath) != AssetDatabase::NormalisePath(currentPath)) return OpenSceneChange::I...` | KILLED |
| 51-51 | `if (playing) return OpenSceneChange::KeptBecausePlaying;` | NOT BUILT |
| 52-52 | `if (dirty) return OpenSceneChange::KeptBecauseEdited;` | NOT BUILT |
| 53-53 | `return OpenSceneChange::Reload;` | NOT BUILT |

AssetReload.cpp: 17 KILLED, 6 NOT BUILT

### `AssetWatcher.cpp` (93 statements)

| Lines | Statement | Verdict |
|---|---|---|
| 20-20 | `return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();` | NOT BUILT |
| 24-24 | `std::error_code ec;` | NOT BUILT |
| 26-26 | `if (ec) return false;` | KILLED after a case was added |
| 27-27 | `out.writeTime = static_cast<int64_t>(written.time_since_epoch().count());` | NOT BUILT |
| 29-29 | `std::error_code sizeError;` | NOT BUILT |
| 31-31 | `out.size = sizeError ? 0 : static_cast<uint64_t>(size);` | NOT BUILT |
| 32-32 | `return true;` | NOT BUILT |
| 36-36 | `std::vector<std::string> found;` | NOT BUILT |
| 37-37 | `std::error_code ec;` | NOT BUILT |
| 38-38 | `if (!fs::is_directory(directory, ec)) return found;` | EQUIVALENT: with no `is_directory` guard `fs::directory_iterator(directory, ec)` of a path that is not a folder sets `ec` and is the end iterator: the loop does not run and the same empty list comes back |
| 42-42 | `std::error_code entryError;` | NOT BUILT |
| 43-43 | `if (it->is_regular_file(entryError) && it->path().extension() == extension) found.push_back(it->path().generic_string...` | NOT BUILT |
| 45-45 | `std::sort(found.begin(), found.end());` | KILLED after a case was added |
| 46-46 | `return found;` | NOT BUILT |
| 61-61 | `++m_totalStats;` | KILLED |
| 62-62 | `return m_stat(path, out);` | NOT BUILT |
| 66-66 | `double whole = 0.0;` | NOT BUILT |
| 67-67 | `return std::modf(static_cast<double>(n) * kGoldenFraction, &whole);` | NOT BUILT |
| 74-74 | `double wait = options.interval;` | NOT BUILT |
| 77-77 | `for (uint32_t i = 0; i < failures && wait > 0.0 && wait < ceiling; ++i) wait *= 2.0;` | NOT BUILT |
| 78-78 | `return std::min(wait, ceiling);` | NOT BUILT |
| 84-84 | `if (interval <= 0.0) return now;` | KILLED |
| 89-89 | `double next = origin + steps * interval;` | NOT BUILT |
| 92-92 | `if (next <= now) next += interval;` | KILLED |
| 93-93 | `return next;` | NOT BUILT |
| 99-99 | `if (path.empty()) return;` | KILLED |
| 100-100 | `if (m_watched.find(path) != m_watched.end()) return;` | KILLED |
| 103-103 | `Entry entry{};` | NOT BUILT |
| 107-107 | `entry.present = stat(path, entry.confirmed);` | KILLED |
| 109-109 | `entry.origin = now + m_options.interval * (1.0 + phaseOfNextWatch());` | KILLED |
| 110-110 | `entry.nextDue = m_options.interval > 0.0 ? entry.origin : now;` | KILLED |
| 111-111 | `m_watched.emplace(path, entry);` | KILLED |
| 115-115 | `size_t added = 0;` | NOT BUILT |
| 117-117 | `if (m_watched.find(file) != m_watched.end()) continue;` | KILLED |
| 118-118 | `Watch(file);` | KILLED |
| 119-119 | `++added;` | KILLED |
| 121-121 | `return added;` | NOT BUILT |
| 125-125 | `if (directory.empty() // m_directories.find(directory) != m_directories.end()) return 0;` | KILLED |
| 127-127 | `Directory entry{};` | NOT BUILT |
| 128-128 | `entry.extension = extension;` | KILLED |
| 129-129 | `entry.present = stat(directory, entry.last);` | KILLED |
| 131-131 | `entry.origin = now + m_options.interval * (1.0 + phaseOfNextWatch());` | KILLED |
| 132-132 | `entry.nextDue = m_options.interval > 0.0 ? entry.origin : now;` | KILLED |
| 133-133 | `m_directories.emplace(directory, entry);` | KILLED |
| 134-134 | `return watchFilesOf(directory, extension);` | NOT BUILT |
| 138-138 | `if (path.empty()) return;` | EQUIVALENT: `Acknowledge("")` without the guard looks the empty path up, finds nothing and calls `Watch("")`, which has its own empty-path guard |
| 140-140 | `auto it = m_watched.find(path);` | NOT BUILT |
| 144-144 | `Watch(path);` | KILLED |
| 148-148 | `AssetStat now{};` | NOT BUILT |
| 154-154 | `it->second.present = false;` | KILLED |
| 155-155 | `it->second.pending = false;` | KILLED |
| 159-159 | `it->second.confirmed = now;` | KILLED |
| 160-160 | `it->second.present = true;` | KILLED |
| 161-161 | `it->second.pending = false;` | KILLED |
| 162-162 | `it->second.failures = 0;` | KILLED |
| 166-166 | `m_watched.erase(path);` | NOT BUILT |
| 170-170 | `m_watched.clear();` | KILLED |
| 171-171 | `m_directories.clear();` | KILLED |
| 175-175 | `m_lastPollStats = 0;` | KILLED |
| 180-180 | `if (now < entry.nextDue) continue;` | KILLED |
| 182-182 | `++m_lastPollStats;` | KILLED |
| 183-183 | `AssetStat seen{};` | NOT BUILT |
| 185-185 | `entry.present = false;` | KILLED after a case was added |
| 186-186 | `++entry.failures;` | KILLED |
| 187-187 | `entry.nextDue = now + backoff(entry.failures);` | KILLED |
| 190-190 | `entry.failures = 0;` | KILLED |
| 192-192 | `entry.last = seen;` | KILLED |
| 193-193 | `entry.present = true;` | KILLED |
| 194-194 | `entry.nextDue = nextRegular(entry.origin, now);` | KILLED |
| 197-197 | `if (moved) watchFilesOf(directory, entry.extension);` | NOT BUILT |
| 208-208 | `std::vector<std::string> changed;` | NOT BUILT |
| 211-211 | `if (now < entry.nextDue) continue;` | KILLED |
| 213-213 | `++m_lastPollStats;` | KILLED |
| 214-214 | `AssetStat seen{};` | NOT BUILT |
| 219-219 | `entry.present = false;` | KILLED |
| 220-220 | `++entry.failures;` | KILLED |
| 221-221 | `entry.nextDue = now + backoff(entry.failures);` | KILLED |
| 224-224 | `entry.failures = 0;` | KILLED |
| 230-230 | `entry.nextDue = nextRegular(entry.origin, now);` | KILLED |
| 233-233 | `entry.pending = true;` | KILLED |
| 234-234 | `entry.pendingStat = seen;` | KILLED |
| 235-235 | `entry.nextDue = now + m_options.settleInterval;` | KILLED |
| 241-242 | `entry.pending = false;   // it went back to what it was: nothing to reload             entry.nextDue = nextRegular(en...` | KILLED |
| 247-247 | `entry.pendingStat = seen;` | KILLED |
| 248-248 | `entry.nextDue = now + m_options.settleInterval;` | KILLED |
| 252-252 | `entry.confirmed = seen;` | KILLED |
| 253-253 | `entry.present = true;` | KILLED |
| 254-254 | `entry.pending = false;` | EQUIVALENT: after a fire the entry stays `pending` with `pendingStat` equal to what it just confirmed; the next look finds the stat equal to `confirmed` and the cancel rule clears it, and a stat that moved is "still moving" exactly as a fresh pending would be |
| 255-255 | `entry.nextDue = nextRegular(entry.origin, now);` | KILLED |
| 256-256 | `changed.push_back(path);` | KILLED |
| 260-260 | `std::sort(changed.begin(), changed.end());` | KILLED |
| 263-263 | `for (const auto& path : changed) m_callback(path);` | KILLED |
| 266-266 | `return changed.size();` | NOT BUILT |

AssetWatcher.cpp: 3 EQUIVALENT, 55 KILLED, 3 KILLED after a case was added, 32 NOT BUILT

### `AssetWatcher.hpp` (9 statements)

| Lines | Statement | Verdict |
|---|---|---|
| 186-186 | `m_first = false;` | KILLED |
| 187-187 | `m_requested = false;` | KILLED |
| 188-188 | `m_since = 0;` | KILLED |
| 189-189 | `return true;` | KILLED |
| 191-191 | `return false;` | NOT BUILT |
| 195-195 | `unsigned m_every;` | NOT BUILT |
| 196-196 | `unsigned m_since{0};` | NOT BUILT |
| 197-197 | `bool m_first{true};` | NOT BUILT |
| 198-198 | `bool m_requested{false};` | NOT BUILT |

AssetWatcher.hpp: 4 KILLED, 5 NOT BUILT

### `EnvironmentSlots.hpp` (19 statements)

| Lines | Statement | Verdict |
|---|---|---|
| 30-30 | `return m_stale[slot] // path != m_paths[slot] // intensity != m_intensities[slot];` | NOT BUILT |
| 35-35 | `m_paths[slot] = path;` | NOT BUILT |
| 36-36 | `m_intensities[slot] = intensity;` | NOT BUILT |
| 37-37 | `m_hasMap[slot] = hasMap;` | NOT BUILT |
| 38-38 | `m_stale[slot] = false;` | KILLED |
| 43-43 | `m_paths[slot].clear();` | KILLED |
| 44-44 | `m_intensities[slot] = 1.0f;` | KILLED |
| 45-45 | `m_hasMap[slot] = false;` | KILLED |
| 46-46 | `m_stale[slot] = false;` | KILLED |
| 55-55 | `if (path.empty()) return 0;` | KILLED |
| 56-56 | `size_t held = 0;` | NOT BUILT |
| 58-58 | `if (m_paths[slot] != path) continue;` | KILLED |
| 59-59 | `m_stale[slot] = true;` | KILLED |
| 60-60 | `++held;` | KILLED |
| 62-62 | `return held;` | NOT BUILT |
| 68-80 | `float Intensity(size_t slot) const { return m_intensities[slot]; }      // One bit a slot, set where the slot holds a...` | NOT BUILT |
| 81-81 | `std::array<float, N> m_intensities{};` | NOT BUILT |
| 82-82 | `std::array<bool, N> m_hasMap{};` | NOT BUILT |
| 83-83 | `std::array<bool, N> m_stale{};` | NOT BUILT |

EnvironmentSlots.hpp: 9 KILLED, 10 NOT BUILT


## The review pass (S31, 19 December 2026, after the first closing)

Two independent reviews of the closing tip (`7208278`) produced sixteen findings, and the pass that fixed them made code ([the card's section](../2026-11-27-plan/cards/S31.md#review-and-fix-pass) lists them by subject). This section is the mutation work of that pass. It was made in a scratch worktree (`/tmp/w4-mut-s31`, a detached checkout with a build tree of its own, removed afterwards), with the same harness, which gained a mode: `text` (no rebuild, only `test_simdriver` is run) for `SupersonicApp.cpp`, whose wiring no suite can construct and `test_simdriver` holds as source text (w01 to w10). The specs are [`tools/specs7.json`](tools/specs7.json) (47, the second run's) and [`tools/specs8.json`](tools/specs8.json) (5, the raw-string prefix); every patch is in [`patches/`](patches/) (the six of removed code apply to `de32c9c`, before their statements were taken out).

**Three runs.** (1) The first, at `de32c9c` (53 specs): 40 killed, 4 did not build (an unused parameter under `-Werror`: r12, r13, r29, r40, each made again with a `static_cast<void>`), 9 survived. The survivors were work: r24, r26 and r27 deleted a reset of the unsettled count that the reset at the start of a change makes redundant, r50 and r51 deleted a regex and a branch of the lint reader that the shape of a declaration already rejects, so **those five statements were taken out** (`9b9312a`); r42 (a multi-line `#define`) was a planted case outside a struct, now inside one; r25 and r37 are below; r61 was a control and not a mutant. (2) The second, at `9b9312a` (47 specs): 45 killed, 2 survived. r25 survived a case that was in the tree: its bound (1.2 s) was above both counts (0.5625 s with the reset, 1.1250 s without), so it held nothing; `af5691d` made it 0.75 s and the mutant is killed (`mutants7c`). r37 is argued below. (3) The third, at `2a2d015` (5 new specs for `endsARawPrefix`): 3 killed, 2 survived because the planted raw strings had no quote in them and an ordinary string hides the same text; `7fdd821` put a quote in each and both are killed.

**Totals:** 58 mutants: 51 killed, 1 survives and is argued equivalent (r37), 5 led to the removal of the statement they deleted (r24, r26, r27, r50, r51) and 1 was a control and not a mutant (r61).

| Mutant | File | What it breaks | Verdict | History |
|---|---|---|---|---|
| `r01-playing-writes-the-status-line` | `core/AssetReload.cpp` | a playing scene's answer writes the status line again: the viewport loses a row at the moment somebody saves the file, and a scene that reads the view hashes differently | **KILLED** | killed |
| `r02-edited-answer-without-a-status-line` | `core/AssetReload.cpp` | the kept-because-edited answer is no longer drawn in the warning colour | **KILLED** | killed |
| `r03-reload-answer-silent-in-the-log` | `core/AssetReload.cpp` | a scene opened again says nothing in the log | **KILLED** | killed |
| `r10-keeps-without-the-stale-flag` | `renderer/EnvironmentSlots.hpp` | a slot that was never invalidated keeps a map its read failed to replace | **KILLED** | killed |
| `r11-keeps-without-a-map` | `renderer/EnvironmentSlots.hpp` | a slot that held no map is given one by a failed read | **KILLED** | killed |
| `r12-keeps-for-another-path` | `renderer/EnvironmentSlots.hpp` | a failed read of ANOTHER file leaves the slot lit by the first file's cubes | **KILLED** | did not build (unused parameter under WERROR), then killed |
| `r13-record-never-keeps` | `renderer/EnvironmentSlots.hpp` | the defect: a failed re-read turns the mask bit off and drops the scene to the analytic grey | **KILLED** | did not build, then killed |
| `r14-record-keeps-the-failed-path-unrecorded` | `renderer/EnvironmentSlots.hpp` | the failed file is not recorded: the slot is wanted again on every frame (a reload loop) | **KILLED** | killed |
| `r20-quick-looks-one-short` | `core/AssetWatcher.cpp` | the cadence falls back one look early | **KILLED** | killed |
| `r21-held-and-moving-swapped` | `core/AssetWatcher.cpp` | a file that is moving backs off and one that is stuck is looked at once an interval | **KILLED** | killed |
| `r22-unsettled-floor-lost` | `core/AssetWatcher.cpp` | an interval shorter than the settle interval is looked at more often than a settle interval | **KILLED** | killed |
| `r23-backoff-exponent-from-the-first-look` | `core/AssetWatcher.cpp` | the held back-off starts eight doublings in | **KILLED** | killed |
| `r24-counter-kept-after-a-settle` | (code since removed) | the next change of a path that once took long to settle starts at the slow cadence | **code removed** | survived: the reset it deleted was redundant with the one that starts a change; **the statement was taken out** (9b9312a) |
| `r25-counter-kept-after-a-new-change` | `core/AssetWatcher.cpp` | a new change starts where the last one left the count (the only reset left: the three deleted ones were redundant with it) | **KILLED** | survived twice: the case written for it allowed 1.2 s and both counts met it (0.5625 s with the reset, 1.1250 s without); bound tightened to 0.75 s in `af5691d`, then **killed** |
| `r26-counter-kept-after-a-revert` | (code since removed) | a change that went back keeps its count for the next one | **code removed** | survived: redundant with the reset that starts a change; **statement taken out** (9b9312a) |
| `r27-counter-kept-by-acknowledge` | (code since removed) | an acknowledged write keeps the count of the change it ended | **code removed** | survived: redundant likewise; **statement taken out** (9b9312a) |
| `r28-warning-every-look` | `core/AssetWatcher.cpp` | the log says it at every look past the eighth | **KILLED** | killed |
| `r29-folder-key-ignores-the-extension` | `core/AssetWatcher.cpp` | a second extension for a folder is ignored without a word (the defect) | **KILLED** | did not build, then killed |
| `r30-unsaved-never-commits` | `editor/EditorLayer.cpp` | an edit the flag has not heard of is not found | **KILLED** | killed |
| `r31-unsaved-commits-in-flight` | `editor/EditorLayer.cpp` | a drag in flight is serialised and committed as one undo step | **KILLED** | killed |
| `r32-unsaved-ignores-the-flag` | `editor/EditorLayer.cpp` | an edit the flag already knows is looked for again (and, when the history has it, missed) | **KILLED** | killed |
| `r33-unsaved-does-not-flag` | `editor/EditorLayer.cpp` | the edit is found and the scene is not flagged: the title bar and the quit prompt do not know | **KILLED** | killed |
| `r34-unsaved-in-flight-needs-no-context` | `editor/EditorLayer.cpp` | ImGui is asked without a context (a headless call crashes) | **KILLED** | killed |
| `r35-unsaved-mouse-not-read` | `editor/EditorLayer.cpp` | the held mouse button is not an edit in flight | **KILLED** | killed |
| `r36-unsaved-widget-not-read` | `editor/EditorLayer.cpp` | an active widget is not an edit in flight | **KILLED** | killed |
| `r37-unsaved-gizmo-not-read` | `editor/EditorLayer.cpp` | a gizmo drag is not an edit in flight | **SURVIVED (equivalent)** | **survived, argued equivalent** (below) |
| `r40-digit-separator-never` | `core/AssetRefs.cpp` | 1'000'000'000 opens a character literal that swallows the header | **KILLED** | did not build, then killed |
| `r41-raw-string-not-read` | `core/AssetRefs.cpp` | a raw string is read as an ordinary one: a `//` or a `"` in it is a comment or a string | **KILLED** | killed |
| `r42-define-continuation-lost` | `core/AssetRefs.cpp` | the lines of a multi-line #define are read as code | **KILLED** | survived: the planted `#define` was outside a struct; moved inside one (`9b9312a`), then killed |
| `r43-aliases-forgotten-between-headers` | `core/AssetRefs.cpp` | an alias made in one header is not known in the next | **KILLED** | killed |
| `r44-only-the-first-declarator` | `core/AssetRefs.cpp` | `std::string a, b;` names only a | **KILLED** | killed |
| `r45-containers-not-opened` | `core/AssetRefs.cpp` | an optional, an array, a vector of strings are not strings | **KILLED** | killed |
| `r46-char-arrays-not-read` | `core/AssetRefs.cpp` | `char path[260]` is no member | **KILLED** | killed |
| `r47-char-pointers-not-read` | `core/AssetRefs.cpp` | `const char* path` is no member | **KILLED** | killed |
| `r48-anonymous-scope-not-inherited` | `core/AssetRefs.cpp` | an anonymous union or struct is not its struct | **KILLED** | killed |
| `r49-attributes-on-a-struct-not-read` | `core/AssetRefs.cpp` | `struct alignas(16) C` and `struct [[nodiscard]] C` are no struct | **KILLED** | killed |
| `r50-static-members-read` | (code since removed) | a static is a member | **code removed** | survived: the regex that named `static`, `typedef`, `friend` and `template` could not change an answer (the shape of the declaration rejects them); **regex taken out** (`9b9312a`) |
| `r51-references-read` | (code since removed) | a reference is a member | **code removed** | survived: the `&` branch likewise; **taken out** (`9b9312a`) |
| `r52-using-alias-ignored` | `core/AssetRefs.cpp` | `using P = std::string;` makes no alias | **KILLED** | killed |
| `r53-typedef-ignored` | `core/AssetRefs.cpp` | `typedef std::string P;` makes no alias | **KILLED** | killed |
| `r54-fs-path-not-read` | `core/AssetRefs.cpp` | `fs::path` is no path | **KILLED** | killed |
| `r60-a-component-header-left-off-the-list` | `tests/test_assetwatcher.cpp` | a header that defines a component and is not scanned (the guard must fail) | **KILLED** | killed |
| `r61-the-list-guard-reads-nothing` | (code since removed) | the guard is switched off: a header left off the list is not noticed (the control that the guard is what fails r60) | **dropped** | not a mutant of the code: a control that switches the guard off; dropped |
| `r70-raw-prefix-after-underscore` | `core/AssetRefs.cpp` | a name with an underscore before its R (`k_R"x"`) is taken for a raw string's prefix | **KILLED** | killed |
| `r71-raw-prefix-after-digit` | `core/AssetRefs.cpp` | a name with a digit before its R (`k2R"x"`) is taken for a raw string's prefix | **KILLED** | killed |
| `r72-u8-prefix-not-known` | `core/AssetRefs.cpp` | `u8R"(...)"` is no raw string: what is inside it is read as members | **KILLED** | survived at `2a2d015`: the planted raw strings held no quote and an ordinary string hides the same text; each holds a quote since `7fdd821`, then killed |
| `r73-wide-prefixes-not-known` | `core/AssetRefs.cpp` | `LR`, `uR` and `UR` strings are no raw strings | **KILLED** | survived at `2a2d015`, likewise; killed since `7fdd821` |
| `r74-no-name-check` | `core/AssetRefs.cpp` | any R before a quote is a raw string's (the reader before the review pass) | **KILLED** | killed |
| `w01-meta-literal-true` | `core/SupersonicApp.cpp` | a packaged game watches a .meta per picture | **KILLED** | killed |
| `w02-bulk-literal-true` | `core/SupersonicApp.cpp` | the overlay is watched whatever the game asks | **KILLED** | killed |
| `w03-bulk-and-meta-swapped` | `core/SupersonicApp.cpp` | the policy's two answers swapped | **KILLED** | killed |
| `w04-saved-hook-in-games-too` | `core/SupersonicApp.cpp` | a game acknowledges saves of a scene it never watches | **KILLED** | killed |
| `w05-drag-drop-request-dropped` | `core/SupersonicApp.cpp` | a path dropped on a component is watched up to eight frames late | **KILLED** | killed |
| `w06-scene-load-request-dropped` | `core/SupersonicApp.cpp` | the paths of a scene just loaded are watched up to eight frames late | **KILLED** | killed |
| `w07-prefab-folder-extension-wrong` | `core/SupersonicApp.cpp` | the prefab folder lists nothing | **KILLED** | killed |
| `w08-status-line-unconditional` | `core/SupersonicApp.cpp` | an announcement with no words blanks the status line | **KILLED** | killed |
| `w09-unsaved-question-dropped` | `core/SupersonicApp.cpp` | a scene edited in the last eight frames is read over from disk | **KILLED** | killed |
| `w10-scene-watched-in-games-too` | `core/SupersonicApp.cpp` | a packaged game watches a scene file it never saves | **KILLED** | killed |

### Survivors argued equivalent (review pass)

- `r37-unsaved-gizmo-not-read`: `ImGuizmo::IsUsing()` is true only while a drag holds the left button, and the check beside it is `ImGui::IsMouseDown(ImGuiMouseButton_Left)`; every state in which the first is true makes the second true, so the answer is the same. The call stays as the statement of what the check is for (a comment in `EditorLayer::HasUnsavedEdits` says so).

## The statement sweep of the review pass

The code the pass added or changed, one statement deleted at a time (`mut.py sweep`, ranges from `tools/stmts.py`; run at `af5691d`, whose sources are those of `9b9312a`, a test file apart): **172 statements** in five files, **90 killed, 61 refused by the compiler** (a declaration, a return, a name left unused under `-Werror`), **21 alive**. Per file: `AssetReload.cpp` (`AnnounceOpenSceneChange`) 10: 8 killed, 2 not built; `AssetWatcher.cpp` (`UnsettledWait`, `directoryKey`, `WatchDirectory`, the pending part of `Poll`) 26: 20 killed, 4 not built, 2 alive; `EditorLayer.cpp` (`HasUnsavedEdits`) 2, and its parts 4 more (3 killed, 1 not built); `EnvironmentSlots.hpp` (`Record`, `KeepsOnFailedRead`, `Clear`, `Invalidate`) 10: 7 killed, 3 not built; `AssetRefs.cpp` (the lint reader, `collapsed` to `FindDrift`) 124: 54 killed, 51 not built, 19 alive. **Every alive statement is below with what was done**; the ones that got a check were run again against the commit that carries it (`sweep8`, `sweep8b`, `sweep8c` in the evidence) and are killed.

| Statement (file:line at `af5691d`) | What it does | Disposition |
|---|---|---|
| `AssetWatcher.cpp:281` `entry.pending = false;` (the settle in `Poll`) | leaves a settled path pending, so a change made before the next look is taken for a still-moving old one and carries its count | **check**: `testAChangeRightAfterASlowOneIsDecidedAtTheSettleInterval`; killed |
| `AssetWatcher.cpp:156` `if (path.empty()) return;` (`Acknowledge`) | the empty path | **equivalent**: `Watch("")` returns on its own empty guard, and the path is not in the table, so `Acknowledge("")` reaches the same state without the line; kept as the statement of what is meant |
| `AssetRefs.cpp:241` `if (open == npos) return i;` | an `R"` with no `(` after it is no raw string | **check**: the ill-formed header of the lint case; killed |
| `:260` the `\r` before a continuation backslash | a `#define` that continues over lines ends at the backslash before a CR | **check**: the same headers with CRLF line endings must say the same; killed |
| `:284` `out.push_back(' ');` | a block comment between two tokens is a space | **check**: `std::string/* glue */heroGluedFile;`; killed |
| `:298-299` the depth count of `splitTopLevel` | a comma inside a call, a template or an index is not a separator | **check**: `std::string(1, 'x')` in a default value and a template inside a template; killed |
| `:315` the `const` taken off a type | `std::string const`, `char* const` | **check**; killed |
| `:316` the trailing space taken off a type | | **redundant**: `collapsed()` takes leading and trailing white space off, so **the statement was taken out** (`7fdd821`) |
| `:320` a leading `::` | `::std::string` | **check**; killed |
| `:356` a space before `<` | `std::vector <std::string>` | **check**; killed |
| `:368` spaces before `const` and `*` | `const char * name` | **check**; killed |
| `:387` `declaration.type += "[]"` | the type text of a character array in the message | **check**: the message says `char[]`; killed |
| `:252` `out.reserve(text.size())` | an allocation | **equivalent**: speed only |
| `:267` `lineStart = false` | a `#` that is not first on its line starts a directive | **equivalent**: in a header a `#` that is not first on its line occurs only in a macro body (skipped as a directive), a string, a character literal or a comment, each consumed by its own branch before this statement matters |
| `:272`, `:276` (the appends of a string and of a character literal) and `:418` (the `""` and `''` `membersOf` puts in their place) | what a literal is replaced by | **equivalent**: the member scanner only has to SKIP a literal (its `;`, `{`, `}` and `(` must not count), and the text of one never reaches a decision; each of the three alone is enough, so no input tells them apart |
| `:355` `if (at == 0) return nullopt;` | a statement that starts with no name | **equivalent**: type `""` is not string-like and not a character, so the next check returns the same |
| `:364` `if (depth != 0) return nullopt;` | an angle bracket that never closes | **equivalent**: the type then does not end in `>`, is not a container and is not a string, so the next check returns the same |
| `:386` `if (declaration.names.empty()) return nullopt;` | a character that is no array has no names | **equivalent**: `membersOf` adds one member per name, so an empty list adds none; the `{` branch's other use of the answer reads a scope or an initialiser, and both read the same members |
| `:453` `statement.clear();` at a `}` | the text before a closing brace | **equivalent** for any header that compiles: the text before a `}` is empty after the last `;`, except in an enumerator list, which is not a declaration of a string |

`endsARawPrefix`, which the pass added (`2a2d015`), was swept and mutated at once (r70 to r74, `sweep8`, `sweep8b`): the statements that can be deleted are killed, and the other two (the `return`, the declaration of `start`) are refused by the compiler.

`SupersonicApp.cpp` is not in the sweep, as before; its statements the review touched (the callback's three answers, the dirty question, the status line's condition, the saved hook, the sweep's triggers) are held as source text by `testTheEditorsAssetWatchingIsWiredTheWayTheCardSays` (19 checks) and the ten mutants w01 to w10.
