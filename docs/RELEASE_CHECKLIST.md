# Release checklist: from v0.9.0 to 1.0

What stands between the release `v0.9.0` and moving the two live games, Penumbra and Magic Portals, onto it. This is the
whole of that list. The [testing queue](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-05-local-testing-queue.md) is much longer and is **not** a
condition: check a feature there when a game first uses it.

`v0.9.0` was built and tested in the cloud (Linux, a software graphics card) and by GitHub's CI on Linux and Windows. The
release notes say exactly what ran. Nobody has played a game on it.

The build commands name Visual Studio 2022, which the laptop has. Use the generator of the Visual Studio the machine has
(`"Visual Studio 18 2026"` for 2026).

Rules for all of it: a failing check is a finding, so report it, and never weaken a test or record a value, picture or
baseline again to get a pass. "Skipped" means not checked. Commit nothing in a game's repository. Write each result at the
foot of this file on a branch `local-verification-windows` made from `develop`, push that branch, and tell the owner.

## The list

- [ ] **1. Build the release on the laptop and run every test.** Agent, the RTX 3060 laptop.
  ```powershell
  git fetch origin --tags
  git checkout v0.9.0
  cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF
  cmake --build build --config Debug --parallel 3
  ctest --test-dir build -C Debug --output-on-failure
  cmake --build build --config Release --parallel
  ctest --test-dir build -C Release --output-on-failure
  ```
  Then, from the checkout's root:
  ```powershell
  $env:VK_LAYER_VALIDATE_SYNC = "1"
  build\Debug\SupersonicEngine.exe --frames 24 --fixed-step --scene assets/scenes/MainScene.scene --screenshot ..\sync-a.png --screenshot-ui ..\sync-b.png --screenshot-every 1
  ```
  Pass: no warning, no failed test, exit 0, `Clean exit with validation active`, and no `SYNC-HAZARD`.

- [ ] **2. Penumbra, old engine against new.** Agent. Use one scratch copy of the game per engine, both at the game's
  `origin/main`, so the two builds never mix. The first keeps the engine the game records; in the second run
  `git -C engine fetch origin --tags` and `git -C engine checkout v0.9.0`. In each:
  ```powershell
  tools\build.bat
  build\tests\test_pn_all.exe
  ```
  Pass: the same verdicts and check counts in both, the `test_pn_render_*` picture suites included.

- [ ] **3. Magic Portals, old engine against new.** Agent, on the PC that holds the converted levels (without them the
  level and route suites are skipped, which is not a pass). Two scratch copies as in 2. In each:
  ```powershell
  tools\parity\port_build.bat
  build\tests\test_mp.exe
  ```
  `port_build.bat` is written for the Visual Studio 2026 Build Tools and the Vulkan SDK 1.4.357.0 in their default places.
  On a machine without them, run its steps from a script of your own outside the clone, with that machine's Visual Studio
  and `-DGLSL_COMPILER=OFF`.

  Pass: 0 failures, the same verdicts and check counts in both, no level, route or picture suite skipped, and every picture
  identical.

- [ ] **4. Both games exported.** Agent, then the owner. Package each game on `v0.9.0` the way its repository does, copy
  it to a folder outside the checkout, and start it from there. Pass: it reaches its menu and a level, and its log has no
  error.

- [ ] **5. Play both games.** The owner. Menus, a level, save, load, resize, minimise and restore, Alt-Tab, quit. Look and
  listen. In Penumbra listen to a looping track and a few effects: MP3 files are decoded by a different decoder than
  before.

## When every box is ticked

1. Tag `v1.0.0` on `main`.
2. Move each game's `engine` submodule to it, in the game's repository, on the owner's word. Neither game's `.gitmodules`
   names an engine branch, and the commits the two record today are in `main` (read on 1 January 2027). The same change
   adds the licence notices the engine now owes: four rows in Magic Portals' `NOTICE.md`, without which its CI fails, and
   `engine/licences/` in Penumbra's three packaging scripts
   ([UPGRADING.md](../UPGRADING.md), "A package that ships this engine owes four more notices").

Not on this list on purpose: HUSK (a test bed), a script plugin under `C:\Program Files` (neither live game uses script
plugins), and Android, iOS and macOS (written, never built).
