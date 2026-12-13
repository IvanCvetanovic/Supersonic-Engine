# S13 mutants, stages 1 and 2 (the world-space fix and the scale model)

One deliberate defect at a time in the code of S13's first two stages, built and run against the suites that can see it. The harness was a shell loop in a scratch worktree
(`git worktree add /tmp/w1-mut-s13 <the stage commit>`; `ninja test_serialize test_undo test_uicanvas test_uiinput test_uilayer`; run each; restore the file); the patches are
the mutation alone. **A suite that exits non-zero killed the mutant**; a mutant that does not compile under `-Werror` is not run and is said so. Release, GCC 13.3.
Later stages' mutants are in [../2026-12-12-s13-mutants](../2026-12-12-s13-mutants/README.md).

The first run of these (the predecessor's, 9 December 2026, logs in `/home/user/w2-evidence/S13/mutants/`, outside git) had ONE survivor, `s2-match-nan-is-height`
(a NaN `match` read as the height end instead of the width end), and the case that kills it was added; every later row is caught.

## Stage 1: `UITextComponent::worldSpace` is saved

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s1-write-always` | writes `"WorldSpace": false` for a screen-space label (every saved scene would change) | test_serialize (2) |
| `s1-read-default-true` | an absent key reads as world-space (every old scene would change) | test_serialize (2) |
| `s1-never-read` | the key is written and not read back | test_serialize (2), test_undo (5) |
| `s1-written-under-false` | the key is written for the wrong value | test_serialize (5), test_undo (4) |

## Stage 2: `UIScaleSettings`, `ScaleFor(size, settings)`, `ScaleOf(registry, rect)`

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s2-height-uses-width` | the default mode divides the width | test_uicanvas (120) |
| `s2-default-clamped` | the first draft's 0.25..8 clamp as a default (moves a panel under 270 px) | test_uicanvas (51) |
| `s2-user-scale-twice` | the player's factor multiplied in twice | test_uicanvas (3) |
| `s2-user-scale-after-clamp` | the player's factor after the limits | test_uicanvas (1) |
| `s2-user-scale-infinite` | an infinite factor is taken at its word | test_uicanvas (1) |
| `s2-match-swapped` | Match runs from the height end to the width end | test_uicanvas (4) |
| `s2-match-unclamped` | `match` outside 0..1 is not held to the ends | test_uicanvas (1) |
| `s2-match-nan-is-height` | a NaN `match` is the height end | test_uicanvas (1) (it SURVIVED the first suite; a case was added) |
| `s2-shrink-takes-the-larger` | Shrink uses the larger of the two ratios | test_uicanvas (13), test_uiinput (2) |
| `s2-width-uses-height` | Width reads the height | test_uicanvas (12), test_uilayer (1) |
| `s2-width-degenerate-unguarded` | a zero width divides | test_uicanvas (1) |
| `s2-reference-unguarded` | a reference of zero divides | test_uicanvas (1) |
| `s2-reference-height-ignored` | the authored reference height is ignored | test_uicanvas (1) |
| `s2-limits-reversed-order` | maximum before minimum | test_uicanvas (2) |
| `s2-scaleof-ignores-context` | `ScaleOf` never reads the registry | test_uicanvas (14), test_uiinput (2), test_uilayer (1) |
| `s2-scaleof-uses-position` | `ScaleOf` reads the rectangle's corner, not its size | test_uicanvas (3) |
| `s2-scaleof-no-default-branch` | the absent-settings answer is not the old one | test_uicanvas (1), test_uiinput (2), test_uilayer (1) |
| `s2-input-pass-old-scale` | the input pass keeps the old one-argument scale | test_uiinput (2) |
| `s2-draw-pass-old-scale` | the draw pass keeps the old one-argument scale | test_uilayer (1) |
| `s2-del-*` (13 files) | each statement of `ScaleFor(size, settings)` and `ScaleOf` deleted in turn (the shrink, match and height guards; the height, width, shrink and match assignments; the minimum, maximum and user lines; the match `t` and its height logarithm) | test_uicanvas for every one; `s2-del-match-assign` does not build under `-Werror` |
