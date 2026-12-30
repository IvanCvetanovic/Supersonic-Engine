# What to check on Windows

A short list of what must be done on Windows before a game can be trusted there. It holds only what Linux and the cloud
cannot show. The full list is [the testing queue](docs/planning/2026-12-05-local-testing-queue.md); row ids point into it.

## Set up

- Install Visual Studio 2026 Build Tools with C++ and its "C++ CMake tools" (for 2022, change the `-G` line), Git for
  Windows, Python 3, the Vulkan SDK 1.4.357.0 and current graphics drivers. If `cmake` does not know the generator, put
  Visual Studio's own first:
  `$env:PATH = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$env:PATH"`
- `git fetch origin`, `git checkout claude/beautiful-cray-qs85oy`, `git pull`. Note the commit and test that one.
- On an older clone, delete `assets\input\default.inputmap` and `src\core\ScriptPluginApi.h`, then `git checkout --` both.
- Use a fresh `build` folder. Where a queue row says `build-msvc`, read `build`; where it names another tree (`w4`, `w5`),
  use this checkout.

Safety rules (more in [LOCAL_AGENT.md](LOCAL_AGENT.md)):

- A failing check is a finding. Report it. Never weaken or skip a test, or re-record a value, picture or baseline.
- Never commit a shader file (`.spv`) built by another compiler. After a build, `git status -- assets/shaders` is empty.
- Do not push to `claude/beautiful-cray-qs85oy` or `main`. Fixes go on `local-fixes/<topic>`, reports on the branch the
  queue row names, else `local-verification-windows`.
- Write each check's result at the foot of this file on that report branch: the machine and its GPU, the commit, pass or
  fail, and for a failure the command and what you got.
- If Smart App Control blocks a program, it did not run. Never turn it off.
- "Skipped" and exit code 77 mean not checked, not passed.

## Checks, in this order

- [ ] **1. Build and run every test.** Agent. Rows RA.01, B2.01. Everything else waits for this.
```powershell
cmake -B build -G "Visual Studio 18 2026" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF
cmake --build build --config Debug --parallel
ctest --test-dir build -C Debug --output-on-failure
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```
Pass: no warnings, and only the known failures (at the end). Recent code has had no Release build with Visual Studio.

- [ ] **2. Recorded runs give the same values.** Agent. Rows 8.36, 8.37, W4.16, W4.17, RA.04, RA.07.
```powershell
$pins = [ordered]@{
  MainScene          = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
  TimeStutter        = "0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f"
  RandomWalk         = "0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823"
  SignalDemo         = "0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573"
  AnimationDemo      = "0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f"
  CameraFollowDemo   = "0:b086263be8971b01,60:a7b1991c1bbadc19,120:6f790cded9ba06e6,180:5ec126fd8a1d1939"
  LevelSwitchReplace = "0:778181e9889a5038,60:2ba59b0c53c171dd,120:8c21c6666af3c9ab,180:1404df547295f773"
  LevelSwitchSwitch  = "0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9" }
foreach ($s in $pins.Keys) { powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File tools/verify-replay.ps1 `
    -Headless -Config Release -Scene "assets/scenes/$s.scene" -ExpectCheckpoints $pins[$s]; "$s exit $LASTEXITCODE" }
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File tools/verify-replay.ps1 -Config Release -ExpectCheckpoints $pins.MainScene
& "C:\Program Files\Git\bin\bash.exe" tools/verify-replay.sh --headless --exe build/tests/Release/additive_replay_host.exe `
    --scene tests/smoke/additive_base.scene --window 320x180 `
    --expect-checkpoints "0:083d70bf3c8e7d6e,60:77119c59a2559296,120:c9a01297673f4c7f,180:1ffafe5933c604d4"
& "C:\Program Files\Git\bin\bash.exe" tools/verify-terrain-scenes.sh --exe build/Release/SupersonicHeadless.exe
```
Pass: every run exits 0. The script's `-Headless` and `-ExpectCheckpoints` options have never been run on Windows. If the
script itself breaks, report it and use `tools/verify-replay.sh` in Git Bash with `--headless --exe
build/Release/SupersonicHeadless.exe`, the same `--scene`, and `--expect-checkpoints` (without it nothing is compared).

- [ ] **3. Each game builds and passes its tests.** Agent. Rows 11.18 to 11.20, 14.24. In a scratch copy of each game,
  build and test twice: with the engine it already uses, then with its `engine` submodule checked out at the commit from
  "Set up". Commit nothing.
```powershell
tools\build.bat                   # Penumbra
build\tests\test_pn_all.exe
tools\parity\port_build.bat       # Magic Portals
build\tests\test_mp.exe
```
Bring each game checkout up to its `origin/main` first: a checkout that is behind records an older engine, and its pins then
fail for things changed since. Pass: the same results and check counts both times; for HUSK too, with its own tests. Magic
Portals has 0 failures and needs the converted levels on the PC.
If an older Windows build saved a scene, prefab or material that names a file with accented or non-Latin letters, save it
again as UTF-8, or the file will not be found (`UPGRADING.md`). Say which files.

- [ ] **4. Graphics on the real drivers, both laptops.** Agent. Rows 2.05, 6.01, 6.11, 6.32, W5.26, W4.201. Use a new
  PowerShell window and close it when this check is done.
```powershell
$env:SUPERSONIC_REQUIRE_DEVICE = "1"; $env:SUPERSONIC_REQUIRE_VALIDATION = "1"
ctest --test-dir build -C Debug -L device --output-on-failure -V
```
Run it three more times, each with one of `VK_LAYER_VALIDATE_SYNC`, `SUPERSONIC_TEST_VULKAN_1_0` and
`SUPERSONIC_TEST_COMPACT_SCENE` also set to `1` (clear it before the next: `Remove-Item Env:NAME`).
Pass: not Skipped, and `validation: active, 0 error(s) reported`. Then the engine itself, on screen:
```powershell
$env:VK_LAYER_VALIDATE_SYNC = "1"
build\Debug\SupersonicEngine.exe --fixed-step --frames 120 --present vsync,uncapped --scene assets/scenes/AllPasses.scene
```
Pass: exit 0 and `Clean exit with validation active`.

- [ ] **5. Two machines compute the same game.** Agent runs, You decide. Rows 8.01, BK.HS18.02.
```powershell
build\Release\SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 600 --record ..\main.replay
# on the other machine, with the file copied over:
build\Release\SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --replay ..\main.replay
```
Do it laptop to laptop, and Windows to the Linux PC. Repeat with a copy of the scene that has `"CanonicalOrder": true`
and `"CanonicalScriptOrder": true` under `"Physics"`. Pass: 600 of 600 ticks; the copy ends `hash=a02d1025a7b6b40f`.
You: a game whose replays or matches cross Windows and Linux may need `StableContactOrder` and `SortedContactExits` (or
`CanonicalOrder`), or the two can drift apart. Turning one on changes its recorded values.

- [ ] **6. An exported game starts elsewhere.** Agent, then You. Rows LT.08, LT.10, BK.HU12.02, BK.HU12.05.
```powershell
build\Release\SupersonicEngine.exe --package "C:\temp\pkg é test" --package-scene assets/scenes/MainScene.scene
Push-Location C:\temp; & "C:\temp\pkg é test\SupersonicEngine.exe" --frames 300; Pop-Location
```
Pass: `"ok":true`, exit 0, and the `supersonic.log` beside the copy says `Running as a packaged game`. Then export each
game loose and packed (`"Pack"` in its export preset): same look and sound. A wrong letter case in a file name fails only
when packed.
You: zip an exported game, send it to a PC that never had Visual Studio (as a download or a mail attachment) and
double-click it. Windows may block it because it is not signed (SmartScreen, Smart App Control). The export does not add
Microsoft's C++ runtime (read in the code, not tried): if a DLL is missing, install the Visual C++ Redistributable there
and report it. The engine's own exported program also opens a console window; say if your games do.

- [ ] **7. Saves and settings survive.** Agent. Rows RA.05, W4.150 to W4.157, W4.176 to W4.180.
```powershell
ctest --test-dir build -C Release -R "test_userdata|test_savegame" --output-on-failure -V
```
Then do those rows' hand tests with `build\tests\Release\settings_host.exe` (W4.150 sets up the variables the rows use;
W4.152 uses the one in `build\tests\Debug`). Pass: no half-written or lost save when a virus scanner holds the file, the
program is killed, or the user name has accented letters.

- [ ] **8. Sound.** Agent runs, You listen and decide. Rows W2.46 to W2.50, W2.58 to W2.60, B3.02.
```powershell
build\tests\Release\test_audio.exe --play assets\audio\ambient.wav 600 0 loop 2>&1 | Tee-Object ..\sound.log
Select-String -Path ..\sound.log -Pattern "output ran dry \d+ time"
build\Release\SupersonicEngine.exe --frames 600 --scene assets/scenes/MainScene.scene --audio-stats
build\tests\Release\audio_listen_host.exe stream "<a long .mp3 from a game>"
build\tests\Release\test_audio.exe --mp3-dir "<Penumbra's sound folder>" > ..\mp3-penumbra.txt
build\tests\Release\test_audio.exe --mp3-dir "<Magic Portals' sound folder>" > ..\mp3-mp.txt
```
Pass: no `output ran dry N time(s)` line, `backend xaudio2`, `underruns 0`.
You: no clicks or stuck sounds; Pause and Stop work; left and right are right. Unplug the headphones while it plays (never
tried). Centred sounds may be 3 dB quieter than with the old output: is that fine?
MP3: a loose file and a packed or streamed one use different decoders on Windows. Expect about 12 ms difference per Magic
Portals file. Over 100 ms in Penumbra would break its audio test. You: keep this, or use one decoder.

- [ ] **9. Window, mouse and screen.** Agent, then You. Rows 9.23, 9.24, 10.06, 10.53, W4.161 to W4.165, BK.HS21.02.
```powershell
build\Release\SupersonicEngine.exe --frames 601 --window 640x360 --max-fps 60
build\Release\SupersonicEngine.exe --frames 601 --window 640x360 --max-fps 144
build\Release\SupersonicEngine.exe --frames 601 --window 640x360 --max-fps 144 --present uncapped
build\Release\SupersonicEngine.exe --scene assets/scenes/MainScene.scene --cursor-mode confined
```
Pass: the `Frame limit` line shows a mean frame of 16.66 to 17.17 ms at 60, and 6.94 to 7.29 ms at 144 with
`--present uncapped` (that run is the limiter's test). Record the default-mode 144 mean as well, with its `Swapchain created`
line and the `Frame Wait` and `Scene Record` rows of the profiler: on one laptop it was 8.3 ms. In the last run,
click the Viewport panel first (until then, and after Escape, the editor keeps the pointer). The pointer then stays in the
window; Alt-Tab frees it.
You: at 125% and 150% screen scaling, clicks land under the pointer. Fullscreen applies and the desktop comes back. Mouse
look turns the same amount at any frame rate.

- [ ] **10. Play each game.** You. Both laptops, with the commit from "Set up": menus, a level, save, load, resize the
  window, minimise and restore, drag it to another monitor, Alt-Tab, quit. Look and listen. Rows 10.57, BK.HS21.05.

## Only if a game uses it

- [ ] **11. Online play.** Agent; two machines need You. Rows RA.02, W5.134, BK.HS16.03.
```powershell
build\tests\Release\test_netsock.exe
& "C:\Program Files\Git\bin\bash.exe" tools/verify-net-udp.sh --exe build/tests/Release/net_peer_host.exe
```
Pass: no failures (CI skipped the first, so read its `NOT CHECKED` line), and every script line says `ok`. Then two
machines on one network (row BK.HS16.03): same hash every tick. Note any firewall prompt.
- [ ] **12. Controllers.** You. Rows W2.70, W2.71, W2.90 to W2.93. A pad is found and drives the game. Unplugging one pad
  leaves the other in its slot. Rumble stops on Alt-Tab, pause and exit.
- [ ] **13. Script plugin (`GameScripts.dll`).** Agent. Rows B2.05, B2.10. Not used by Penumbra or Magic Portals. An
  exported game must run its scripts, also when its player may not write into its folder (Program Files). The 30 December
  run did not try that; the code then would have run no script there. To check without administrator rights, take write
  access away from a copy of the exported game, run it from that folder with `--frames 120`, and give the access back:
  `icacls <folder> /deny "$($env:USERNAME):(WD,AD)"`, then `icacls <folder> /remove:d "$env:USERNAME"`. Pass: the lines
  `no file can be made in` and `loaded GameScripts.dll with 27 script(s)`, and no `No script named` line.
- [ ] **14. Other languages.** You. Row BK.HU4.02. Set Windows to that language; the game shows it.
- [ ] **15. Loading the next level ahead of time.** Agent. Row W4.208: run its command with one of the game's `.mp3`
  files. Pass: exit 0, the line `the new level appeared in frame`, `0 failed decodes held`, and
  `[AudioEngine] Loaded <that file>`.

## Known failures

The last full Visual Studio run is the laptop's of 30 December, at the bottom of this file.

- `test_audio` and `test_packedassets` still fail on the MP3 difference (55 and 1 checks). Another count is new.
- `test_savegame`, `test_userdata`, `test_hotreload`, `test_orderindependence` and `test_textshaping` end Skipped, and
  `test_netsock` did in CI. Without Developer Mode, so do `test_packaging`, `test_exportpreset` and `test_assetio`. Others
  may, and say why.
- `test_userdata` may now and then fail one write with "Permission denied". Run it a few times and report the count.
- `test_ai` is slow in Debug (267 s on the laptop). A wrong recorded value in it is a real finding.

## Not needed before shipping

Android, iOS and macOS. Speed benchmarks. The look and feel of the editor. The rest of the testing queue is still worth
doing later.

## Changed since the first report: run these again

Changed in the cloud on 30 December, after the laptop's run at `790f9abb`. None of it has been built by MSVC.

- **Checks 1 and 13.** `test_lookup` should compile now. `tools/ShaderTool.cmake` follows symlinks and junctions itself, so
  `ctest --test-dir build -C Release -R test_shaderlock -V` should report 0 failures; with Developer Mode on, no `NOT RUN` line.
- **Check 13, a folder the player may not write.** An exported game installed there ran none of its scripts; the engine now
  loads the plugin from where it is. Do the new part of check 13, and `ctest --test-dir build -C Release -R test_hotreload -V`
  (0 failures; its cases for a copy that cannot be made run on Windows).
- **Temporary folders.** The suites now remove what they make under `%TEMP%`. Delete the old `%TEMP%\supersonic*`,
  `%TEMP%\ss_*`, `%TEMP%\hp11_*` and `%APPDATA%\Supersonic Override Test`, run `ctest`, and list what is left.
- **Check 3, Magic Portals.** The engine now has `core/FrameRateControl.hpp`, `LaunchOptions::AllowsFrameCap` and
  `DynamicResolution::SetFrameCap` (`UPGRADING.md`). Build the game's current `main` again with the engine at this branch's tip, the
  way you did before, and report **every** compile error, not only the first: build with
  `cmake --build <build folder> --config Release -- /p:StopOnFirstFailure=false` or, with Ninja, `-- -k 0`. Then run `test_mp`.
- **Check 3, HUSK.** Clone the current `main` of `Test-Game` (not the stale copy at `D:\Test Game`) and run check 3 on it too.
  Commit nothing.
- **The four `test_mp_timebase` failures on the older checkout** are not Windows: Linux gives the same numbers. They measure
  two physics defects fixed since (a box at rest that walked, and a bounce that happened across a gap). The game's current
  `main` expects the new behaviour.
- **Checks 8, 9 and 15.** The commands above are corrected. Check 9's new line tells the limiter apart from the display path.
  The frame limiter now makes up a frame that ran late by less than one interval, so run check 9 again.

## Results: Windows 11, RTX 3060 laptop, 30 December 2026

Report branch `local-verification-windows`. I pushed nothing; nothing in any game was committed. No test, value,
picture or baseline was changed, and no `.spv` was written: `git status -- assets/shaders` was empty each time I looked after a build
(I did not save every one) and is empty now.

**Commit tested:** `790f9abb98f9c4c82f8e751d3936b1886a5ce261` (`claude/beautiful-cray-qs85oy`), in a fresh clone; the tree
was clean each time I looked after a build or test run (not every `git status` was saved), and is clean now.

### The machine

| | |
|---|---|
| Computer | MSI Katana GF76 12UE, Intel Core i7-12700H (14 cores, 20 threads), 16 GB RAM |
| OS | Windows 11 Pro 10.0.26300. Developer Mode on. Smart App Control off (it was off when I started; I did not touch it). `LongPathsEnabled=1` |
| GPUs, in Vulkan order | **0:** Intel Iris Xe, driver 31.0.101.3729 (2022-03-10), Vulkan 1.3.227. It drives the panel (1920x1080, 60 Hz; the display reports a 144 Hz maximum). **1:** NVIDIA GeForce RTX 3060 Laptop, driver 621.01 (WDDM 32.0.16.2101, 2026-10-19), Vulkan 1.4.357, 6 GB |
| Engine log | `Selected Physical GPU: NVIDIA GeForce RTX 3060 Laptop GPU (Type: Discrete GPU)`, with the Intel GPU offered first and the 3060 second. The Intel driver is more than four years old, so "current drivers" is not true of it; I did not update it. |
| Compiler | Visual Studio 2022 Community **17.14.38010.16 (17.14.47) for every build**; the Build Tools 2022 are installed too, at the same version, and CMake picked Community. MSVC 19.44.35230.0 (`cl.exe` of toolset 14.44.35207, dated 10 November 2026), Windows SDK 10.0.26100.0. **Note:** I first wrote down 17.14.37930.15 (17.14.46). The installer records (`state.json`, `previousCatalogInfo` and `updateDate`) show both instances were updated from that to 38010.16 at 10:39 (Community) and 10:41 (Build Tools) local time on the morning of the run, 16 seconds before my first configure (10:42:05). **I started no installer:** none of the 238 tool calls of my session (checked in its transcript) runs one, my first call of the session was at 10:35, and the two updates (10:39 and 10:41) fell while my calls were reading files, asking for tool versions and cloning the local checkout. Other installers also ran on this PC before my first call (the Visual C++ 2022 14.50.35719 runtimes at 10:29, Office Click-to-Run at 10:30 to 10:31). I do not know what started them; the compiler (`cl.exe` 19.44.35230.0) did not change. |
| Other tools | CMake 3.31.6, Ninja 1.13.1, Git 2.51.0.windows.1 (`core.autocrlf=true`), Python 3.11.9, Vulkan SDK 1.4.357.0 |
| glslc | `shaderc v2026.3`, `spirv-tools v2026.3`, `glslang 11.1.0-1493-g168d452a`, `Target: SPIR-V 1.0` (the pinned compiler) |
| Other | 18 Vulkan instance layers. Implicit ones from OBS, GOG Galaxy, Epic, Steam and Fossilize are installed; GOG Galaxy's loader notes (`Layer name GalaxyOverlayVkLayer... does not conform to naming standard`) appear under `[Validation]` in every engine log of a run with the validation layer on (Debug and the validation builds); the Release engine logs have none. They are not errors. Windows Defender's real-time protection is off. Malwarebytes is registered (I did not check whether its real-time scanning runs). `bash` on PATH is the WSL stub with no distribution, so Git Bash was called by its full path; there is no `python3`, only `python`. |

**Where it differs from "Set up":** Visual Studio 2022, not 2026 (generator `"Visual Studio 17 2022" -A x64`); the Vulkan
SDK is on `D:\VulkanSDK`, not `C:\VulkanSDK`; builds used `--parallel 6` (the command line is not in the logs); I worked under `D:\sv`, and used `D:\sv\tmp` where
a check says `C:\temp`. I installed nothing. Exit codes were read from the console as each command ended; where a saved log has no exit line (the engine runs of checks 8 and 13, check 11, and the `fixtures.py` commands in the two handoffs) the code is not preserved there.

### Result by check

**Check 1, build and run every test: FAIL** (known failures plus two new ones).
- `cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF`, then Debug and Release builds
  and `ctest` for each. **0 compiler warnings** (configure prints the expected `No GLSL compiler found` notice, because of `-DGLSL_COMPILER=OFF`), and one source file that does not compile, `tests/test_lookup.cpp`: three error messages from the one line 407, and the build exits 1. The same in Debug, Release and a validation build (below).
  Debug build 10 min 4 s, Release 14 min 11 s. Debug ctest 28 min 43 s, Release 4 min 28 s: 155 entries each, **4 failed and
  8 skipped in both**.
- **Failed:**
  1. **`test_lookup` does not compile** (new). `tests/test_lookup.cpp(407,5)`: `C3688 invalid literal suffix 'hi'`,
     `C2017 illegal escape sequence`, `C2660 'test::report': function does not take 4 arguments`. Line 407 is
     `CHECK(SceneSerializer::DeserializeFromString(quoted, scene(R"("Groups": ["say \"hi\"", "tab\there", "café"])")).ok);`.
     MSVC's traditional preprocessor mis-reads a raw string that contains `\"` inside a macro argument. `/utf-8` is already
     on, so it is not a code-page problem. To confirm, with no source change: `$env:CL = "/Zc:preprocessor"`, then building
     only `test_lookup` in Release built and passed (0.29 s). I deleted that build output and did not apply it. Two ways
     to fix it: add `/Zc:preprocessor` to the target, or write the literal without a raw string. The suite is **Not Run**.
  2. **`test_shaderlock`: 6 of 297 checks fail** in Debug and Release (new). Three "scratch --out ... symlink" cases are not
     refused (expected exit 3, got 0), the SCRATCH banner is written, and a blob digest changes. All of it happens inside
     the test's own folder (`build/tests/test_shaderlock/fk`); the repository stayed clean. Cause, shown by a 5-line CMake
     script: on CMake 3.31.6 for Windows, `get_filename_component(<v> <path> REALPATH)` and `file(REAL_PATH)` do **not** follow
     a native symlink (`IS_SYMLINK` and `READ_SYMLINK` do). `st_real_path` in `tools/ShaderTool.cmake` uses REALPATH, so
     the guard cannot see through a symlink on Windows.
  3. `test_audio`: **55 of 3101 checks** fail. Known (the MP3 difference); the same count as CI.
  4. `test_packedassets`: **1 of 138** fails. Known; the same count as CI.
- **Skipped (8), with the reason each printed:** `test_netsock` (this system accepts a send to port 0); `test_userdata`
  (3 POSIX-only cases); `test_savegame` (5 cases; one is skipped unconditionally on Windows: `tests/test_savegame.cpp:3320-3322` has
  `#if defined(_WIN32)` straight into `notChecked("a symbolic link as the slot file: creating one needs a privilege or developer
  mode on Windows ...")`, so that case is NOT CHECKED here whatever Developer Mode says; `cmake -E create_symlink` does work on
  this PC); `test_audiospatial` and
  `test_audiotransport` (a real audio device opened); `test_hotreload` (Windows ignores the read-only folder attribute);
  `test_textshaping` (no dlopen or libfribidi); `test_orderindependence` (the pinned digest is libstdc++'s `unordered_set`
  order).
- **Compared with "Known failures":** `test_ai` (267 s in Debug, 4.6 s in Release), `test_camerarig3d` and
  `test_tilecollision` **passed** (so `test_ai` has now finished under Visual Studio). `test_packaging`, `test_exportpreset`
  and `test_assetio` passed (not skipped), as Developer Mode is on. `test_hotreload`, `test_orderindependence` and
  `test_userdata` ended Skipped, not failed. `test_userdata` ran at least five times (the Debug and the Release ctest, a
  verbose Release re-run of the eight Skipped suites, and the Release ctests of the two shader handoffs) and was Skipped every
  time: its 3 POSIX-only cases do not run on Windows. No `Permission denied` appears in any saved log. As WINDOWS.md asks, I then ran it ten more times in Release, one at a time
  (`check1-test_userdata-x10.log`): **0 failures in 10 runs**, each `462 checks, 0 failures` and Skipped, no `Permission denied`.
- Engine, 30 frames in Debug from the repository root: exit 0, `Clean exit with validation active`, and the 3060 line above.

**Check 2, recorded runs: PASS.** All 11 commands exit 0: the 8 headless scenes with `-Headless -ExpectCheckpoints`, the
windowed MainScene run, `additive_replay_host`, and `verify-terrain-scenes`. Every pinned checkpoint matched,
`reproduced N of N` printed, and the planted-corruption controls diverged. The script's `-Headless` and
`-ExpectCheckpoints` options work on Windows. One line is **NOT CHECKED** by the script itself: the TimeStutter
first-divergence-kept guard.

**Check 3, each game builds and passes: PARTLY CHECKED: two suites fail (Penumbra's known one, and a new one in Magic Portals with the new engine) and one build breaks.** Scratch copies of Penumbra
and Magic Portals under `D:\sv\games` (copies of the two checkouts on this PC, which are behind their `origin/main` as of each
one's last fetch on 11 December: Penumbra by 61 commits, Magic Portals by 125). **HUSK (the repository `Test-Game`): NOT CHECKED.** Only a stale clone is on this PC, `D:\Test Game` (HEAD of 10 July, the Rust original; the Supersonic port of HUSK is only in its older fetched refs, and the remote's `main` is newer), so I did not build or test it.
- **Penumbra** (`tools\build.bat`, `build\tests\test_pn_all.exe`): with its own engine (`889f0205`) the build exits 0 (the only
  compiler warning is `D9025 overriding '/W4' with '/W0'`, which the engine's own CMake raises on its vendored sources, `engine/CMakeLists.txt:452`; it is not from the game), and the tests give 17 suites, **16 passed, 1 failed**. With the engine at `790f9abb`:
  the same, and the 17 per-suite check counts are identical. The failure is `test_pn_render_hud` (14986 checks, 18 failures,
  `tests/test_pn_render_hud.cpp:2596`, for example `2400x1080 es "Jogador versus Jogador": a glyph ... past the box`).
  WINDOWS.md says it was already failing.
- **Magic Portals**: `tools\parity\port_build.bat` cannot run on this PC. It hard-codes
  `...\Visual Studio\18\BuildTools\...\vcvars64.bat` and `-DGLSL_COMPILER=C:/VulkanSDK/1.4.357.0/Bin/glslc.exe`. I used
  `D:\sv\games\mp_build.bat`, which does the same with this PC's VS 2022 and `GLSL_COMPILER=OFF`.
  - The checkout's engine as it stood (`710bffc7`) **does not build**: `game/sim/ContactOrder.cpp(84): error C2039:
    'integrateAfterSolve': is not a member of 'Supersonic::RigidBodyComponent'`. The game's own `HEAD` records `4261485d`;
    the copy's engine was not at that commit.
  - With the engine at the commit the game records (`4261485d`): build exits 0, `test_mp`: 78 suites, **43 passed, 35
    skipped, 0 failed**. The skips need the converted levels (`out\levels`, `SUPERSONIC_MAGICPORTALS_LEVELS`), which are not on this PC, and some suites also need `chapters.json` or the original game's extracted assets (`reference\extracted`, empty here). Enhanced's own data (`data\`, 7 JSON files) is present. So "0 failures" holds only for what ran.
  - With the engine at `790f9abb`: build exits 0, `test_mp`: 78 suites, 42 passed, 35 skipped, **1 failed: `test_mp_timebase`,
    301 checks, 4 failures** (the same 301 as at the pin, where it has 0). The failing lines are
    `tests/test_mp_timebase.cpp:648` (`the engine's bounce is a speculative one: the gap at the first turn is -1.311110`,
    wanted more than 0.5) and `:998`, `:999`, `:1001` (the engine's friction solve walks a crate, a heavy crate and a barrel
    along a flat floor at `0.000000` units a second; wanted more than 3.0, 3.0 and 5.0, and not asleep). At the pin the same
    lines print 5.745 units a second (crate) and 8.779 (barrel). So the new engine changes what this game's test
    measures; **I have not compared with Linux, so I do not know that it is Windows-only.** The two commits are 2075 apart.
- Every game build in this check prints only that `D9025` line as a compiler warning (12 to 15 times a build, all on the engine's vendored files), plus, from the game's batch script, a `'vswhere.exe' is not recognized` line at the start, and at configure the expected `No GLSL compiler found` notice.
- No file of either game was changed (`git status` in each shows only the moved `engine` pin of my scratch copy).
  **NOT CHECKED:** I did not search either game's saved scenes, prefabs or materials for accented or non-Latin file names
  (the `UPGRADING.md` note), so I cannot say which files.

**Check 3 again, on each game's current `origin/main` (run the same day, after the first report): PENUMBRA PASSES BOTH WAYS; MAGIC PORTALS PASSES WITH ITS OWN ENGINE AND DOES NOT BUILD WITH `790f9abb`.**
Fresh clones of the two repositories from GitHub, `main` as it was at the time (scratch copies under `D:\sv\games2`, not the checkouts
of the first run, which are 61 and 125 commits behind). Each was built twice, strictly one after another (and tested whenever the build succeeded): once with the
engine commit its own `main` records, once with its `engine` submodule at `790f9abb`. Nothing was committed or changed in either
game: `git status` of each copy shows nothing for the first pass and only the moved `engine` pin for the second. Logs:
`check3main-*` in `D:\sv\logs`. The only compiler warning in any of the four builds is the engine's `D9025` line (14 or 15 of them; the failed build is a partial one,
see below). Every build also prints, as in the first run, the `'vswhere.exe' is not recognized` line and CMake's `No GLSL compiler found`
notice (the scripts look for glslc at `C:\VulkanSDK`; it is on `D:\VulkanSDK`).

| | Game `main` | Engine commit it records | With that engine | With the engine at `790f9abb` |
|---|---|---|---|---|
| Penumbra | `d4725eaf` (19 November, record of release 1.0.13) | `1a051282` (engine `main`, 2036 commits before `790f9abb`) | build exits 0 (2 min 48 s); `test_pn_all`: 17 suites, **17 passed, 0 failed** | build exits 0 (4 min 36 s); **17 passed, 0 failed**, the 17 per-suite check counts identical |
| Magic Portals | `8db9282d` (5 December) | `97e86acc` (28 November, on `origin/friction-fixed-tangent` only) | build exits 0 (6 min 44 s); `test_mp`: 103 suites, **57 passed, 46 skipped, 0 failed**; `test_mp_timebase` 319 checks, 0 failures | **build fails** (exit 2, after 4 min 11 s); `test_mp` not run |

- **Penumbra:** `test_pn_render_hud` now passes, with 15443 checks and 0 failures, with either engine. At the first run's older checkout
  it failed 18 of 14986, so WINDOWS.md's remark that it "was already failing" no longer holds on `main`. Penumbra's `tools\build.bat`
  needed no change on this PC: it finds Visual Studio 2022, and with no glslc at its default `C:\VulkanSDK` place it builds with
  `GLSL_COMPILER=OFF`, so the committed shaders are used as they are.
- **Magic Portals with its own engine:** 0 failed. The 46 skipped need what is not on this PC: 43 of them the converted levels (`out\levels`,
  absent), 11 of those also `chapters.json` (not there), and 5 name the original game's extracted assets (`reference\extracted`, not in
  a fresh clone; three of the five need no levels, and one also names `out\data\achievements.json`). Enhanced's own data (`data\`, 7
  JSON files) is there. So "0 failures" holds only for what ran: of the 57 suites that passed, 41 ran in full and 16 ran in part, with
  cases skipped inside them (`test_mp_timebase` among them: its level and census cases).
  `tools\parity\port_build.bat` is still tied to Visual Studio 18 BuildTools and `C:/VulkanSDK/...glslc.exe` on this `main`, so I used
  the same wrapper as before (`D:\sv\games\mp_build.bat`: VS 2022, `GLSL_COMPILER=OFF`).
- **Magic Portals with `790f9abb` does not build:** `game\MagicPortalsLayer.cpp(27): fatal error C1083: Cannot open include file:
  'core/FrameRateControl.hpp'` and `game\RunKind.hpp(54): error C2039: 'AllowsFrameCap': is not a member of
  'Supersonic::LaunchOptions'`. The build stopped at these first failures (step 473 of 571, `-j 6`), so the list is partial:
  `tests/test_mp_framerate.cpp` and `tests/test_mp_langlayer.cpp` include the same missing header and would fail too. The engine commit the game records, `97e86acc` ("Frame rate: a game may cap it; the loop waits on a
  fixed schedule before it reads input ...", 23 files, 1384 lines added), is **not an ancestor of `790f9abb`**: it sits on
  `origin/friction-fixed-tangent`, one commit that `claude/beautiful-cray-qs85oy` does not have, and `790f9abb` holds 2066 commits that
  commit's line does not. `790f9abb` has its own frame limiter (`src/core/FrameLimiter.*`, `FramePacer.hpp`, `--max-fps`) but neither
  `core/FrameRateControl.hpp` nor `LaunchOptions::AllowsFrameCap`. I did not compare the two designs. Because of this, the
  `test_mp_timebase` failure of the first run (4 checks at `790f9abb`, on the older game checkout) could not be re-run on current
  `main`. That checkout is an ancestor of `main`, and `main`'s `test_mp_timebase.cpp` has since changed those four assertions: it now
  expects the bounce gap in `-8.0 .. 0.5` (line 662) and the crate, heavy crate and barrel *not* to creep (`speed < 0.01`, lines
  1011-1014), where the old file wanted more than 3.0 or 5.0 units a second. With its own engine, `main`'s suite prints the same
  numbers that failed before (a stone turning round 1.31 units into the floor, a crate at 0.000 units a second) and passes. Whether `main`'s test passes at `790f9abb` is untested,
  because that pairing does not build.
- **Accented or non-Latin file names (the `UPGRADING.md` note):** I scanned both clones. No tracked file in either game has a non-ASCII
  name (868 entries in Penumbra and 692 in Magic Portals, one of each being the `engine` submodule), and no scene, entity, prefab,
  material or JSON file in them names a file with a non-ASCII letter, so nothing in the two repositories needs re-saving. That scan
  cannot see a scene or save an older Windows build wrote outside the repository. In Penumbra, 37 text files are not valid UTF-8:
  `extracted/app/data.enml`, `scenes/level1.esc` and `level3.esc`, 25 original scripts (`extracted/app/*.as`), 8 original shaders
  (`extracted/app/data/*.cg`) and `game/third_party/tinyxml/tinystr.cpp`. They are Latin-1 text (Portuguese messages, names in
  comments); none names a file with a non-ASCII letter. Magic Portals has none. **HUSK: NOT CHECKED**, see the note under the first
  run.

**Check 4, graphics on the real drivers: PASS.** `ctest -L device` in Debug with `SUPERSONIC_REQUIRE_DEVICE=1` and
`SUPERSONIC_REQUIRE_VALIDATION=1`, four runs (plain, then with `VK_LAYER_VALIDATE_SYNC`, `SUPERSONIC_TEST_VULKAN_1_0` and
`SUPERSONIC_TEST_COMPACT_SCENE`): none skipped, the 3060 selected, `validation: active, 0 error(s) reported` in all.
`test_device` 542 checks (532 compact), `test_gpupass` 1604 (1174 compact). The engine on `AllPasses.scene` with
`VK_LAYER_VALIDATE_SYNC=1 --fixed-step --frames 120 --present vsync,uncapped`: exit 0, `Clean exit with validation active`
(FIFO switched to Immediate at frame 40). Only the GOG Galaxy loader notes appeared.

**Check 5, two machines compute the same game: THIS LAPTOP'S HALF PASSES; the cross-machine half is NOT CHECKED.**
`SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 600 --record` then `--replay`: 600 of 600 ticks
reproduced, final `hash=1c079c7532ff3e39`. The copy with `"CanonicalOrder": true` and `"CanonicalScriptOrder": true`:
600 of 600, **`hash=a02d1025a7b6b40f`**, the value WINDOWS.md expects. The recordings are `D:\sv\main.replay` (606 bytes)
and `D:\sv\main_canonical.replay` (615 bytes), ready to copy to the other laptop and the Linux PC. Not run: replaying on
another machine; the decision about `StableContactOrder`, `SortedContactExits` and `CanonicalOrder` is yours.

**Check 6, an exported game starts elsewhere: THE AGENT'S FIRST STEP PASSES; the rest is NOT CHECKED.**
`SupersonicEngine.exe --package "D:\sv\tmp\pkg é test" --package-scene assets/scenes/MainScene.scene` returned
`ok: true`, `files: 144`, `bytes: 9746626`, `skipped: ["assets/fonts"]`. The packaged program run from another folder with
`--frames 300` exited 0, and its `supersonic.log` says `Running as a packaged game: pkg é test (assets/scenes/MainScene.scene)`
with the 3060 selected. Not done: exporting each game loose and packed; the "You" steps (a zipped copy on a PC that never
had Visual Studio, SmartScreen, the C++ runtime, and whether a console window opens).

**Check 7, saves and settings survive: THE HAND ROWS ALL GIVE WHAT THE QUEUE EXPECTS; the two suites end Skipped, so they are partly NOT CHECKED.** I ran `ctest -R "test_userdata|test_savegame"`
(its output was not saved); the verbose Release re-run of all eight Skipped suites (`check1-release-skips-verbose.log`) shows both
Skipped, for the reasons above, having passed every check they made (`test_userdata` 462 checks, `test_savegame` 2119, 0 failures);
the Debug run shows only `Skipped`. Hand rows with `settings_host.exe` and the
slot host, by their row ids:
- W4.150: Developer Mode on, `LongPathsEnabled=1`, Defender real-time protection off. `fsutil file queryCaseSensitiveInfo
  C:\scratch\s20`: case sensitivity is disabled. `fsutil fsinfo volumeinfo C:` needs administrator and was denied, so the
  volume's own flags are not recorded. Registered antivirus products: Windows Defender (real-time protection off) and
  Malwarebytes (productState 397312); I did not check whether Malwarebytes' real-time scanning runs.
- W4.151, W4.152 (Release and Debug): generations 1 and 2 written, `check` read generation 2 from the primary file; the
  folder held `settings.json` and one `.bak` of 307,330 bytes each.
- W4.153 (150 ms hold): generation 3 written, exit 0. W4.154 (long hold): `write failed: could not replace ...: Access is
  denied.`, exit 1; `check` read generation 3 whole; no `.tmp-` file was left.
- W4.155 (process killed after `HALF`): `check` read generation 3; a 153,665-byte temp file stayed; the next write
  (generation 6) succeeded.
- W4.156 (`APPDATA=C:\scratch\Žarko Ćirić`): written to `...\SettingsHost\settings.json`, exit 0, no ASCII-named twin.
- **W4.157 (297 characters), written down as the row asks: the write FAILS cleanly.** `write failed: could not make the
  folder for C:\scratch\ddd...\settings.json: The system cannot find the path specified.`, exit 1, no file and no `.tmp-`
  file. It left two empty parent folders (levels 1 and 2 of the 3-level path). `LongPathsEnabled=1` is set, so the host
  evidently is not long-path aware (the row says the manifest question is open). The leftover listing in `check7.log` used a
  `\\?\` path and printed nothing, so I do not count it; I re-ran the row at the end with a plain-path listing
  (`check7-w4157-rerun.log`): the same message and exit 1, levels 1 and 2 exist (101 and 192 characters), level 3 does not, and
  there is no file; I removed those two folders again.
- W4.176 to W4.178: the short hold succeeds; a whole-write hold fails with `Access is denied.`, exit 1, leaving exactly
  `host.sav`, `.bak` and `.bak2` and no `.bak3`; with `.bak` held there is a warning and exit 0.
- W4.179: all seven `TerminateProcess` steps match the record (leftover temp before `committed`, generation 5 from
  `committed` on, 3 files after `pruned`), and every next write succeeded.
- W4.180: the non-ANSI slot folder (`Zoë Ünal 日`) worked, 3 writes.
- The scanner-hold rows were simulated by the rows' own file holds only: Defender real-time protection is off here, and
  Malwarebytes' state is not known, so these rows say nothing about a real scanner.

**Check 8, sound: THE AGENT'S PART PASSES, with one expectation NOT CHECKED; the "You" items are NOT CHECKED.**
- `test_audio.exe --play assets\audio\ambient.wav 600 0 loop`: 600.00 s on the real device, `XAudio2 output device ready (48000
  Hz, 2 channel(s), 3 x 480 frames)`, 1 voice, 0 stolen, 0 refused, exit 0. **`Select-String -Pattern "ran dry"` matches 1
  line, but it is the closing sentence ("Any 'ran dry' line above is an underrun"), not an underrun.** There is no
  underrun line, so the pass condition holds; the command as written reads as a failure.
- `SupersonicEngine.exe --frames 600 --scene assets/scenes/MainScene.scene --audio-stats`: `backend xaudio2, 48000 Hz, 2
  channel(s)`, `stream 698 callbacks, underruns 0, glitches 0, latency 45.2 ms`, exit 0.
- `test_audio --mp3-dir` on Penumbra's `soundfx` folder: 16 decoded, 0 failed; 12 of the 16 carry a length FINDING, worst
  **2291 frames = 51.95 ms, under the 100 ms limit** (long files differ by about 11.97 ms, short ones by 30 to 52 ms).
- **Magic Portals' own MP3s: NOT CHECKED.** Its repository holds no audio (`reference\extracted` and `reference\apk` are empty and there is no `out` folder; `data\` holds only
  Enhanced's JSON tables). As a
  stand-in I ran the folder of 12 MP3s in the Ethanon sample project: all 12 decode, and they differ by 58 to 79 ms
  (smallest 57.76 ms, worst 3486 frames = 79.05 ms), not the "about 12 ms" expected. These are not the game's files, so this says nothing
  about that expectation.
- Not run: `audio_listen_host.exe stream`, and the listening items (clicks, Pause and Stop, left and right, unplugging
  the headphones, the 3 dB question, one decoder or two).

**Check 9, window, mouse and screen: FAIL at 144 as written; the third command and the "You" items are NOT CHECKED.**
Release, `--frames 601 --window 640x360`, the machine idle (1.7 percent CPU), power plan Balanced, present mode Mailbox:

| Command | `Frame limit` line, mean frame | Pass band |
|---|---|---|
| `--max-fps 60` | 601 frames in 10.000 s, **16.667 ms** (a repeat gave the same) | 16.66 to 17.17: **pass** |
| `--max-fps 144` | 601 frames in 4.988 s, **8.313 ms** (repeats: 8.369 and 8.325) | 6.94 to 7.29: **fail** |

To see whether the limiter or the present path sets the pace, I ran more limits (single runs; `check9-sweep.txt`, a transcription of
the console output, as only the first two commands have a raw log): 100 gives 10.000 ms, 120 gives 8.336, **200 gives 8.352 and
240 gives 8.346**, so limits of 144, 200 and 240 all land at about 8.33 ms (120 frames a second) in Mailbox. I did not try the
limits between them, and `--max-fps 0` (no limit) printed no summary line, so the unlimited Mailbox rate is unknown.
`--max-fps 144 --present uncapped` (Immediate) gave **6.944 ms**, which matches 144 (one run), and `--present vsync` (FIFO)
16.634 ms. So with Immediate the frame time matched 144, and with Mailbox it stayed near 8.33 ms for limits of 144 and above. The
Intel GPU drives the panel and the display runs at 60 Hz here. **The cause (the present path, the compositor, the copy between
the two GPUs, or the engine's pacing) is not established.** The third command and the "You" items (125 and 150 percent
scaling, fullscreen, mouse look) were not run.

**Check 10, play each game: NOT CHECKED** (You).

**Check 11, online play: THE AGENT'S PART PASSES; two machines NOT CHECKED.** `test_netsock.exe`: 566,797 checks, 0 failures,
and exit **77**, with `NOT CHECKED here: a send the system fails: this system accepts a send to port 0`.
`tools/verify-net-udp.sh --exe build/tests/Release/net_peer_host.exe`: exit 0, every line `ok`, every process pair agreed on
every tick. I was not watching the screen, so whether a firewall prompt appeared is unknown. The two-machine run (BK.HS16.03) is not done.

**Check 12 (controllers) and check 14 (other languages): NOT CHECKED** (You).

**Check 13, script plugin: THE AGENT'S PART PASSES, except that `test_hotreload` is Skipped and the Program Files case is NOT CHECKED.** The exported package (check 6) holds
`GameScripts.dll` and its `game.manifest` has `"ScriptPlugin": true`. Run from another folder with `--frames 120`: exit 0,
`[HotReload] loaded GameScripts.dll with 27 script(s) (reload #1)`, 27 `Registered plugin script` lines. In a copy with the
key removed: exit 0, no scripts, and one warning that names the key (`... GameScripts.dll is there and this game does not
load it: a game loads the script plugin only when game.manifest has "ScriptPlugin": true.`), as row B2.10 expects. The
package was made with `--package`, not from the editor. B2.05's six suites: `test_simdriver`, `test_gameruntime`,
`test_packaging`, `test_scriptabi` and `test_platform` passed in Debug and Release; `test_hotreload` was Skipped in both.
The copy was never put under Program Files (it needs administrator rights to write there).

**Check 15, loading the next level ahead of time: PASS for `.mp3`, `.ogg` and `.flac` (second run), after a first run that did not reach the level change.**
- First run, as WINDOWS.md writes it: `level_change_host.exe --scene assets/scenes/MainScene.scene --frames 420 --window 1280x720`
  with `SUPERSONIC_LEVEL_HOST_PREPARE=1` and `SUPERSONIC_LEVEL_HOST_CLIP` set to one of Penumbra's `.mp3` files (`fase.mp3`,
  2,405,271 bytes): exit 0, no `[AudioClip]` line, `[LevelHost] decode cache: 31 requested, 25 taken (0 waited for), 8 misses,
  3 shared requests, 0 failed decodes held`. **But the log also says `the new level never appeared (run longer: --frames 420 at
  the defaults)`**: the clip was decoded when the next level was prepared (tick 60), and the level change at tick 240 was never
  asked for. On this PC the engine runs about two frames to a tick in Mailbox (see check 9), so 420 frames end near tick 210.
- Second run, `--frames 900`, everything else the same (logs `check15-level-clip-*-900.log`), exit 0 each time, no `[AudioClip]`
  line, `0 failed decodes held` (the decode cache line is the same, 31 / 25 / 0 / 8 / 3, in all three), `RequestLoad` at tick 240
  and the new level appearing two frames later:
  - W4.208 `.mp3`: `fase.mp3` (120.047 s); the load asked for in frame 491, the new level in frame 493.
  - W4.209 `.ogg`: Penumbra's `fire.ogg` (332,801 bytes, 20.062 s); frames 478 and 480.
  - W4.210 `.flac`: `fixture.flac` (20,498 bytes, mono, 1 s), a test file of another project on this PC, which I only read; frames
    479 and 481.
  I did not check by ear that the clip plays in the new level.
- **Control, so the pass means something.** The same command with a plain-text file named `not-really.ogg`
  (`check15-level-clip-CORRUPT-ogg-900.log`) also exits 0 and also prints **no** `[AudioClip]` line, so that absence alone would not
  have caught a failed decode. What moves is the decode cache line: `31 requested, 24 taken (0 waited for), 9 misses, 3 shared
  requests, 1 failed decodes held`, against `25 taken, 8 misses, 0 failed decodes held` with a real clip. So the pass above rests on
  `0 failed decodes held` and the counts, as the queue's row says.

### Things for the owner to decide or fix

1. `tests/test_lookup.cpp:407` does not compile with MSVC (above); the whole suite does not run.
2. The shader-lock scratch guard cannot see a symlink on Windows (`tools/ShaderTool.cmake`, `st_real_path`); `test_shaderlock`
   fails 6 of 297 there (of 284 at the W6-1 commit, which has fewer checks).
3. Magic Portals' `tools\parity\port_build.bat` is tied to Visual Studio 18 BuildTools and `C:\VulkanSDK` (still so on `main`).
   On its current `main` the game does not build with the engine at `790f9abb`: it records `97e86acc`, which is on
   `friction-fixed-tangent` only and has the `FrameRateControl` API that `790f9abb` lacks (see "Check 3 again"). On the older
   checkout, `test_mp_timebase` failed 4 checks with the engine at `790f9abb` (and passed at that game's own pin); that could not
   be re-run on current `main`, whose test has since changed (see "Check 3 again").
4. `--max-fps` 144, 200 and 240 all give about 8.33 ms in Mailbox mode on this machine, where Immediate gave 144 (check 9). Is this
   one laptop's present path, or the engine?
5. Check 15's command as written (`--frames 420`) does not reach the level change here: the row's pass condition holds, but the
   level never appeared. Longer runs (`--frames 900`) did.
6. The Intel graphics driver here dates from March 2022. Should I update it? (Nothing is installed without your word.)
7. `C:\scratch` is left empty on this PC (the folders under it are deleted; the tool refused to delete `C:\scratch`
   itself). What I made by hand is under `D:\sv`: the clone, three worktrees, the build folders, the logs (`D:\sv\logs`) and
   the replay files. The test programs themselves also leave folders on `C:` as they run: about 67 folders named
   `supersonic*` or `ss_*` under `%TEMP%`, and `%APPDATA%\Supersonic Override Test`; I did not clean those. Check 7's slot rows
   wrote under `%TEMP%\s20r2`, which no longer exists.
