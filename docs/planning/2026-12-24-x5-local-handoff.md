# Local verification handoff: export presets (X5), 24 December 2026

**Read this first if you are the agent asked to verify X5 on the owner's PC and laptops.** The Rules of the earlier handoffs apply unchanged: a failing check is a
finding and never a number to re-pin; record each machine's OS, compiler and CMake versions; report on a branch, not `main`.

The work is [card X5](2026-11-27-plan/cards/X5.md). Its queue rows are LT.01 to LT.06 in [the local testing queue](2026-12-05-local-testing-queue.md) under "Round B,
lane b1". Nothing here draws through the engine's renderer, touches a shader, a tick, a hash or a recording.

## What it is

`export_presets.json` at a project's root names exports; *File > Export...* runs one. `GamePackager::Package` plans, refuses, writes, lists what it wrote in
`package.manifest.json`, and removes what the previous export of that folder wrote and this one does not. *File > Package Standalone Game* is unchanged.

## What the cloud checked (Linux x64, GCC 13.3, Release with `-DSUPERSONIC_WERROR=ON`)

- `test_exportpreset` 504 checks and `test_packaging` 330 checks, 0 failures (581 and 386 once S33 is on top; 617 and 418 after the review fixes). Symlinks, non-ASCII names and the refusals ran on a Linux file system.
- The one-click package's files and `game.manifest` bytes are pinned by a test that passed before the refactor.
- Thirteen planted defects, all caught ([2026-12-24-x5-mutants](2026-12-24-x5-mutants/README.md)).
- The dialog is drawn in every state in a headless ImGui context. **Nobody has seen it or clicked it.**

## What the cloud could not check

MSVC and every Windows path rule (drive letters, backslashes, names outside the code page, paths past 260 characters, junctions), and the dialog on a screen.

## What to do

1. **LT.01** MSVC Release build with `SUPERSONIC_WERROR=ON`, then `ctest --test-dir build -C Release -R "test_exportpreset|test_packaging" -V`. Expect 0 failures.
   Without Developer Mode, Windows refuses symlinks: the link cases print `NOT CHECKED`, `test_packaging` and `test_exportpreset` end Skipped and count fewer checks (their floors are now 500 and 660).
2. **LT.02** In the editor, write a preset whose `"Output"` is `"dist/Ünicode folder é"` (the file is UTF-8) and export it. Expect a folder with exactly that name,
   and `package.manifest.json` listing as many files as are on disk beside it.
3. **LT.03** A preset with `"Output": "C:/x"`, then one with `"Output": "dist\\x"`. Expect each to be refused on reading, with a message naming `Output`.
4. **LT.04** An output deep enough to pass 260 characters. Expect success with every listed file present, or a partial or refused status that says so. Never
   success with files missing. Record which happened.
5. **LT.05** Export once; inside the output make a junction (`mklink /J`) to a folder outside it that holds a file; export again. Expect the junction and the file to
   survive.
6. **LT.06** (a person) *File > Export...* with no file offers "Create default preset", which writes one; it then lists name, platform and output; Export puts a line
   in the status bar; with a broken file the dialog shows the error and offers only Close, and the file is left as it was. Judge wording and layout.

## Outcome
