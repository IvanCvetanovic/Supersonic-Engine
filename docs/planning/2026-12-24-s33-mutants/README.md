# S33: planted defects

`tools/run_mutants.py --build <Release build tree>` puts each back one at a time, runs the check named and restores the source. A patch of
each is in `patches/`. Run on 24 December 2026 (Linux x64, GCC 13.3): 11 of 11 caught, none survived.

| Id | Defect | Caught by |
|---|---|---|
| M01 | A notices root with no `licences/index.tsv` is taken anyway | `test_packaging` |
| M02 | A text the index names and `licences/` lacks is not noticed | `test_packaging` |
| M03 | `"Notices": false` is ignored by the packager | `test_packaging` |
| M04 | The preset's `Notices` never reaches the options | `test_exportpreset` |
| M05 | `--package` packages with no scene | `test_exportpreset` |
| M06 | `--package`'s folder does not replace the preset's `Output` | `test_exportpreset` |
| M07 | A partial package exits as a refusal | `test_exportpreset` |
| M08 | A flag given twice is allowed | `test_exportpreset` |
| M09 | Another program's flag on the line is ignored | `test_exportpreset` |
| M10 | `--import-assets` runs before the line is refused | `tools/verify-package.sh` |
| M11 | The command's export is not strict | `tools/verify-package.sh` |

The notices lint has its own controls: `tools/verify-notices.sh --selftest` (ten planted breakages of the texts, the index and the table,
each of which must fail).
