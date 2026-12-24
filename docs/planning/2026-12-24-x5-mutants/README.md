# X5 planted defects

Measured 24 December 2026, GCC 13.3, Release with `-DSUPERSONIC_WERROR=ON`. Thirteen defects, at least one against each of the
packager's seven refusal rules, planted one at a time against `test_packaging` (330 checks) and `test_exportpreset`
(504 checks). All thirteen are caught at the closing commit.

```bash
python3 docs/planning/2026-12-24-x5-mutants/tools/run_mutants.py --build <Release build tree> [--only M01,M05]
```

It edits the sources in place and puts each back (an interrupt included); each row's unified diff is in `patches/`.

| Id | Defect | Caught by |
|---|---|---|
| M01 | A missing executable is not looked for | `test_packaging` |
| M02 | An output folder that cannot be made is not noticed | `test_packaging` |
| M03 | A folder inside `assets/` is allowed as the output | `test_packaging` |
| M04 | A folder somebody else filled is taken for ours | `test_packaging` |
| M05 | What the manifest names need not be in the package | `test_packaging` |
| M06 | `RequireTrees` is ignored | `test_packaging` |
| M07 | A package without shaders is allowed | `test_packaging` |
| M08 | Excludes are not applied | `test_packaging` |
| M09 | The clean-up follows a link to its parent | `test_packaging` |
| M10 | The marker says complete before anything is written | `test_packaging` |
| M11 | A preset's unknown key is let through | `test_exportpreset` |
| M12 | A `..` part counts as a relative path | `test_exportpreset` |
| M13 | Reading a preset loads its fonts into the editor | `test_exportpreset` |

What the first pass found: M02 survived, and showed that the planner's own check for an output under a file could not be told
from the one the write already makes. The planner's copy was removed, and `test_packaging` now asks the refusal of the plain
(not strict) package too.
