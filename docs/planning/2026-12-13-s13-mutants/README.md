# S13 mutants, the review pass (13 December 2026)

The review of S13 (`0c09aac..94a76d5`, eighteen findings) was answered with code in `a1c2625`, `944867d`, `ad1f164`, `dc472fb`, `aa06753` and `2daf695`, and with the boundary cases of the commit after them. This folder is the mutation pass over
that code and those cases: one deliberate defect at a time, built in a scratch worktree (`git worktree add --detach /tmp/w2-mut-s13r 2daf695`, then the final test files copied in) and run against the suite that can see it. **A suite that exits
non-zero killed the mutant**; a mutant that does not compile under `-Werror` is not run.

**The tree is a DEBUG build with `-D_GLIBCXX_ASSERTIONS`** (`cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-D_GLIBCXX_ASSERTIONS -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF`), which is the point: ImGui's own asserts are on
(the review's first finding was that no cloud gate ran with them on), and an out-of-range `std::vector` read aborts instead of reading on. Three mutants are killed only there and are marked. GCC 13.3, lavapipe is not involved (no suite here needs a device).

The harness is the stage-3 one (`tools/run_mutants.py`, with one change: the child's output is decoded with `errors='replace'`, because a mutant of the log text put a 0xFF byte into it and the first run died of a `UnicodeDecodeError`, which is a kill and was
not the harness's to stop at). `tools/sweep.py` is the statement-deletion sweep, unchanged. The mutants are in `tools/mutants_r.py` (`MUTANTS_MODULE=mutants_r python3 tools/run_mutants.py WT OUT [ids|all]`), the mutation alone for each of them is in
`patches/` (**all 89 apply to the tip with `git apply --check`**), and the logs are outside git in `/home/user/w2-evidence/S13/mutants-r/` (`final/run.tsv` is the run below), `sweeps-r/`.

**The suites run with `TMPDIR` set to a folder of their own.** `test_uitext` keeps its files in `<temp>/supersonic_uitext_test`, so two runs at once (a mutant's, and the author's own test run beside it) delete each other's fixtures. That happened once in this
pass (a run of the author's failed for a file that "cannot be read") and is why the final run below was made again, whole, with nothing else running a test.

## What the pass found, and what was done

The first run of the 89 (logs `run1.tsv`, `run2.tsv`, `surv/`, `surv2/`) had these alive or not compiling; each was answered, and every one is killed in the final run below.

- **A first font that starts at 0xFFFFFFF8** (`r-ttc-start-wraps`): the 12-byte header added in 32 bits wraps to 4, inside the file. Case `ttc_offset_wraps.ttc`.
- **A font header that ends on the file's last byte** (`r-ttc-start-ge`): refused for the missing tables, not for starting past the end. Case `ttc_header_at_end.ttc`.
- **A list of fonts that fills the file** (`r-ttc-list-ge`) and **a table directory that is the file's last bytes** (`r-dir-ge`): both ARE fonts and both were refused by a `>=` that nothing held. Two accepted layouts in `testEveryKindOfFontFileIsLetThroughAndOnlyThose` (`collection_list_to_edge.ttc`, and `collectionWithTheDirectoryLast`, which moves each table of the Arabic fixture ahead of its directory).
- **A table one byte under what stb_truetype reads** (`r-len-head-53`, `r-len-hhea-35`, `r-len-maxp-5`) and **a cmap one byte short of its records** (`r-len-cmap-records-off-by-one`): cases `short_by_one_*` and `cmap_one_short.ttf`.
- **A cmap that is the last three bytes of the file** (`r-len-cmap-header`, `r-len-cmap-header-none`): the count of records would be read from outside the buffer. Case `cmap_at_the_end.ttf`, which is NOT given the trailer every other damaged file gets (the first version was, and the trailer put the count back inside the file: the two mutants survived it).
- **The line that says a damaged FALLBACK file is left out of a face** (`r-flush-built-without-says-never`): a face of a good font and a damaged one, whose line says the face is built without it and which is built.
- **A reference height of exactly zero** (`r-scale-refheight-zero-ok`): the references of `ScaleFor` were tested with an infinity, a minus infinity and a NaN, and the width with zero, but not the height with zero. A grid of every bad value, on either axis and both, in every mode.
- Five mutants did not compile (`-Werror` on a tautology, on an unused variable and on an unused function) and were rewritten: `r-sfnt-anything`, `r-ttc-version-any`, `r-flush-check-skipped`, `r-flush-assert-not-restored`, `r-flush-debuglog-not-restored`.
- **`r-define-always-queues` restores the old `Define` exactly** (it always queued), and `r-define-failed-never-retried` is the other half of the new rule: the `Define` cases of `ad1f164` were written with their fix, and these two are what they fail on.

## The 89 mutants: 88 killed, one equivalent (the final run)

### whyNotAFont: the size, the first word, the collection

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-size-floor-100` | a file of exactly 100 bytes is let through (ImGui asserts on it) | `test_uitext` |
| `r-size-floor-101` | a file of 101 bytes is called too short | `test_uitext` |
| `r-size-floor-none` | there is no size floor | `test_uitext` |
| `r-size-ceiling-none` | a file over 2 GiB is let through (needs a 2 GiB file to see: unobservable here) | SURVIVES: EQUIVALENT in this environment: it takes a font file of more than 2 GiB to reach, and the guard exists because ImGui takes the size as an int. Not tested; the line is one comparison. |
| `r-sfnt-no-truetype` | a plain TrueType first word is refused | `test_uitext` |
| `r-sfnt-no-otto` | an OpenType-CFF first word is refused | `test_uitext` |
| `r-sfnt-no-true` | an old Mac TrueType first word is refused | `test_uitext` |
| `r-sfnt-anything` | any first word is a font | `test_uitext` |
| `r-ttc-not-read` | a collection is not a font | `test_uitext` |
| `r-ttc-version-only-1` | a collection of version 2.0 is refused | `test_uitext` |
| `r-ttc-version-any` | any collection version is read | `test_uitext` |
| `r-ttc-count-zero` | a collection of no font is not refused by name | `test_uitext` |
| `r-ttc-list-wraps` | the list of fonts is measured in 32 bits, so a huge count wraps past the check | `test_uitext` |
| `r-ttc-list-ge` | a list of fonts that ends exactly at the end of the file is refused | `test_uitext` |
| `r-ttc-list-none` | the list of fonts is not held inside the file | `test_uitext` |
| `r-ttc-start-none` | the first font may start past the end of the file (an out-of-range read) | `test_uitext` |
| `r-ttc-start-ge` | a first font that starts exactly 12 bytes before the end is refused | `test_uitext` |
| `r-ttc-start-wraps` | the start of the first font is added in 32 bits | `test_uitext` |
| `r-ttc-inner-tag-none` | the first font of a collection need not start like a font | `test_uitext` |

### whyNotAFont: the table directory and the tables

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-dir-none` | the table directory may run past the end of the file | `test_uitext` |
| `r-dir-ge` | a directory that ends exactly at the end of the file is refused | `test_uitext` |
| `r-table-end-none` | a table may run past the end of the file | `test_uitext` |
| `r-table-end-ge` | a table that ends exactly at the end of the file is refused | `test_uitext` |
| `r-table-end-wraps` | the end of a table is added in 32 bits, so a huge length wraps past the check | `test_uitext` |
| `r-table-first-of-name` | the LAST table of a name is the one checked (stb_truetype reads the first) | `test_uitext` |
| `r-tag-text-unfiltered` | a table tag with a control byte or a high byte is put into the log as it is | `test_uitext` |

### whyNotAFont: the tables a face needs and how long they must be

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-need-cmap` | a font without a cmap is let through | `test_uitext` |
| `r-need-head` | a font without a head is let through | `test_uitext` |
| `r-need-hhea` | a font without an hhea is let through | `test_uitext` |
| `r-need-hmtx` | a font without an hmtx is let through | `test_uitext` |
| `r-need-maxp` | a font without a maxp is let through (stb_truetype then takes 65535 glyphs) | `test_uitext` |
| `r-need-loca` | a glyf font without a loca is let through | `test_uitext` |
| `r-need-outlines` | a font with neither glyf nor CFF is let through | `test_uitext` |
| `r-need-cff-or-glyf-swapped` | the outline rule is the wrong way round | `test_uitext` |
| `r-len-head-53` | a head one byte short is let through | `test_uitext` |
| `r-len-head-55` | a head of the right length is refused | `test_uitext` |
| `r-len-hhea-35` | an hhea one byte short is let through | `test_uitext` |
| `r-len-hhea-37` | an hhea of the right length is refused | `test_uitext` |
| `r-len-maxp-5` | a maxp one byte short is let through | `test_uitext` |
| `r-len-maxp-7` | a maxp of the right length is refused | `test_uitext` |
| `r-len-cmap-header` | a cmap shorter than its own header is read (the count is read past its table) | `test_uitext` (killed by the standard library's assertion (exit 134) in a tree built with `-D_GLIBCXX_ASSERTIONS`: the only difference is a read of the count one byte past the buffer, which a plain Release build does not stop (ASan does)) |
| `r-len-cmap-header-none` | a cmap shorter than four bytes has its count read past its table | `test_uitext` (as `r-len-cmap-header`) |
| `r-len-cmap-records-none` | a cmap shorter than its own list of records is let through | `test_uitext` |
| `r-len-cmap-records-off-by-one` | a cmap one byte short of its records is let through | `test_uitext` |
| `r-len-cmap-count-offset` | the cmap count is read from the version word | `test_uitext` |

### FlushPending: the refusals

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-flush-check-skipped` | the file check is never asked: every file reaches ImGui | `test_uitext` |
| `r-flush-refusal-falls-through` | a file that is refused is logged and then handed to ImGui anyway | `test_uitext` |
| `r-flush-refusal-said-every-time` | the refusal of a file is said again at every build of the face | `test_uitext` |
| `r-flush-refusal-without-why` | the refusal does not say why | `test_uitext` |
| `r-flush-built-without-says-never` | the line never says the face is built without a refused fallback file | `test_uitext` |
| `r-flush-assert-left-on` | ImGui is not told to answer a file it cannot open with null: in a build with asserts on it aborts (killed only by a Debug tree) | `test_uitext` (killed only in a build with ImGui's asserts ON (the Debug tree, where the process aborts, exit 134); a Release (NDEBUG) tree cannot see it) |
| `r-flush-assert-not-restored` | the assert switch is left off after the flush | `test_uitext` (checked through the context's own setting after the flush) |
| `r-flush-debuglog-left-on` | ImGui says its own refusal into its debug log as well | `test_uitext` |
| `r-flush-debuglog-not-restored` | the debug-log switch is left off after the flush | `test_uitext` |
| `r-flush-null-font-not-refused` | a file ImGui will not open is not logged | `test_uitext` |
| `r-flush-null-said-every-time` | the refusal of ImGui is said again at every build of the face | `test_uitext` |

### Define

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-define-always-queues` | defining a face again always builds it again (the atlas grows by its files each time) | `test_uitext` |
| `r-define-ignores-files` | defining a name again with OTHER files is taken for the same | `test_uitext` |
| `r-define-built-only` | a face that is queued and not yet built is queued twice (generation moves) | `test_uitext` |
| `r-define-queued-only` | a face that is built and defined again is built again | `test_uitext` |
| `r-define-failed-never-retried` | a face that could not be built is never tried again | `test_uitext` |
| `r-define-same-bumps-generation` | defining a face again moves the generation though nothing changed | `test_uitext` |

### ScaleFor (the settings overload)

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-scale-refheight-not-finite` | an infinite reference height makes every scale zero | `test_uicanvas` |
| `r-scale-refwidth-not-finite` | an infinite reference width makes every scale zero | `test_uicanvas` |
| `r-scale-refheight-zero-ok` | a reference height of zero is divided by | `test_uicanvas` |
| `r-scale-refwidth-zero-ok` | a reference width of zero is divided by | `test_uicanvas` |
| `r-scale-width-nan` | a NaN width in Width mode is passed on | `test_uicanvas` |
| `r-scale-shrink-x-nan` | a NaN width in Shrink mode is passed on | `test_uicanvas` |
| `r-scale-shrink-y-nan` | a NaN height in Shrink mode is passed on | `test_uicanvas` |
| `r-scale-match-x-nan` | a NaN width in Match mode is passed on | `test_uicanvas` |
| `r-scale-match-y-nan` | a NaN height in Match mode is passed on | `test_uicanvas` |
| `r-scale-match-nan-t` | a NaN match is passed into the interpolation | `test_uicanvas` |
| `r-scale-match-end-0-not-exact` | Match 0 goes through exp(log(.)): a few ulp from Width | `test_uicanvas` |
| `r-scale-match-end-1-not-exact` | Match 1 goes through exp(log(.)): a few ulp from Height | `test_uicanvas` |
| `r-scale-match-end-0-is-height` | Match 0 answers Height | `test_uicanvas` |
| `r-scale-match-end-1-is-width` | Match 1 answers Width | `test_uicanvas` |
| `r-scale-match-clamp-above-1` | a match above one is extrapolated | `test_uicanvas` |
| `r-scale-height-nan-differs` | Height answers a NaN window differently from the one-argument rule | `test_uicanvas` |
| `r-scale-usercale-not-finite` | an infinite user scale is multiplied in | `test_uicanvas` |

### The floors (a case dropped from runTests())

| Mutant | What it breaks | Caught by |
|---|---|---|
| `r-floor-packaging` | the last case of test_packaging is no longer run, and the suite still passes unless its floor is the count | `test_packaging` |
| `r-floor-assetdatabase` | the last case of test_assetdatabase is no longer run, and the suite still passes unless its floor is the count | `test_assetdatabase` |
| `r-floor-serialize` | the last case of test_serialize is no longer run, and the suite still passes unless its floor is the count | `test_serialize` |
| `r-floor-undo` | the last case of test_undo is no longer run, and the suite still passes unless its floor is the count | `test_undo` |
| `r-floor-uilayer` | the last case of test_uilayer is no longer run, and the suite still passes unless its floor is the count | `test_uilayer` |
| `r-floor-uiinput` | the last case of test_uiinput is no longer run, and the suite still passes unless its floor is the count | `test_uiinput` |
| `r-floor-gameruntime` | the last case of test_gameruntime is no longer run, and the suite still passes unless its floor is the count | `test_gameruntime` |
| `r-floor-uicanvas` | the last case of test_uicanvas is no longer run, and the suite still passes unless its floor is the count | `test_uicanvas` |
| `r-floor-uitext` | the last case of test_uitext is no longer run, and the suite still passes unless its floor is the count | `test_uitext` |
| `r-floor-bitmapfont` | the last case of test_bitmapfont is no longer run, and the suite still passes unless its floor is the count | `test_bitmapfont` |

## The statement-deletion sweeps

`tools/sweep.py` over every line the review pass wrote or changed (a statement on one line, deleted, the suite rebuilt and run; a deletion that does not compile is "not a mutant"): `UIFonts.cpp` 68 to 161 (the byte readers, the tag checks and `whyNotAFont`),
172 to 190 (`Define`), 275 to 330 (the part of `FlushPending` that refuses a file), and `UICanvas.cpp` 29 to 74 (the settings overload of `ScaleFor`). Logs: `/home/user/w2-evidence/S13/sweeps-r/`.

| Range | Candidates | Killed | Not a mutant (does not build) | Survived |
|---|---|---|---|---|
| `UIFonts.cpp` 68 to 161 | 43 | 19 (18 on the first run, and the one below after a case was added) | 23 | 1 |
| `UIFonts.cpp` 172 to 190 | 12 | 7 | 5 | 0 |
| `UIFonts.cpp` 275 to 330 | 28 | 10 | 14 | 4 |
| `UICanvas.cpp` 29 to 74 | 22 | 10 | 11 | 1 |

Survivors, each explained:

- `UIFonts.cpp:108` `if (size > 0x7FFFFFFFull) return ...`: the same as `r-size-ceiling-none`, unobservable without a 2 GiB file.
- `UIFonts.cpp:122` `return "it does not start like a font";` **was alive on the first run**: with it deleted a web font fell through to the table directory and was refused there, for another reason, and the case looked only for "is not a font file". The web-font check now also wants "does not start like a font"; killed on the second sweep (`sweeps-r/uifonts-check-122.tsv`).
- `UIFonts.cpp:286` `continue;` after the line for a file that cannot be read: EQUIVALENT. Without it the empty buffer goes to `whyNotAFont`, which would say "too short", and that line is not written, because the path is already in the set of files reported.
- `UIFonts.cpp:299` `config.FontDataOwnedByAtlas = true;`: EQUIVALENT. `true` is `ImFontConfig`'s own default; the statement says it where a reader would look. (The stage-4 mutant that set it to `false` is killed: `s4-flush-owned-by-atlas-false`.)
- `UIFonts.cpp:316` `continue;` after the line for a file ImGui will not open: EQUIVALENT. Without it `primary = added` is a null assigned to a null (`primary == nullptr` is the condition), or nothing.
- `UIFonts.cpp:326` `if (name.empty()) return nullptr;` in `Resolve`: EQUIVALENT, and not the review pass's: the lookup that follows it finds no face named "" and answers null.
- `UICanvas.cpp:67` `break;` at the end of the last case of the switch: EQUIVALENT (control falls out of the switch either way).

## The inspector, and what no suite can reach

`aa06753` (the HUD Image's Path box commits on Enter or when it is left, and not at every key) is in `InspectorPanel.cpp`, which no suite drives, so there is nothing to mutate against. It was held by a probe of the ImGui call pattern instead
(`/home/user/w2-evidence/S13/rf-probe-pathfield.cpp` and `.txt`: twelve characters typed, twelve commits with the old pattern, none while typing and one at Enter or on leaving the box with the new one), and is a step of the local handoff (U9).
