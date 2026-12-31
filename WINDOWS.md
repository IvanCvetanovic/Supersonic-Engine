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
MP3: the engine decodes it with `dr_mp3` here as everywhere. `--mp3-dir` also says, file by file, how that differs from
Windows' own decoder, which played loose files before. You: listen to a looping track and an effect.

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

- `test_audio` and `test_packedassets` failed on the two MP3 decoders' difference until the engine used one. They should
  pass now; no MSVC has run them since.
- `test_savegame`, `test_userdata`, `test_hotreload`, `test_orderindependence` and `test_textshaping` end Skipped, and
  `test_netsock` did in CI. Without Developer Mode, so do `test_packaging`, `test_exportpreset` and `test_assetio`. Others
  may, and say why.
- `test_userdata` may now and then fail one write with "Permission denied". Run it a few times and report the count.
- `test_ai` is slow in Debug (267 s on the laptop). A wrong recorded value in it is a real finding.

## Not needed before shipping

Android, iOS and macOS. Speed benchmarks. The look and feel of the editor. The rest of the testing queue is still worth
doing later.

## Changed since the second report: run these again

Changed in the cloud on 30 December, after the laptop's second run (`34b102b`). None of it has been built by MSVC.

Before you pull, keep the engine you have: `Copy-Item -Recurse build\Release ..\engine-34b102b`. The second bullet compares with it.

- **Check 13, a folder the player may not write.** An exported game installed there ran none of its scripts; the engine now
  loads the plugin from where it is. Do the new part of check 13, and `ctest --test-dir build -C Release -R test_hotreload -V`
  (0 failures; its cases for a copy that cannot be made run on Windows).
- **Two frames on the graphics card at once.** With three swapchain images, which this laptop gets, every frame waited for
  the one before it. It no longer does (`UPGRADING.md`, "The renderer keeps two frames in flight"), so work that was never on the
  card together now can be. The cloud could not make that happen; it only read the code. Please look for anything wrong:
  - Check 4 again, all of it, including the run with `VK_LAYER_VALIDATE_SYNC`. Then the same engine run with
    `--present uncapped --frames 600` on `assets/scenes/MainScene.scene`. Pass: no `SYNC-HAZARD` and no validation error.
  - `python tools/fixtures.py diff --base ..\engine-34b102b\SupersonicEngine.exe --new build\Release\SupersonicEngine.exe`.
    Pass: every picture identical. A difference is a finding: keep both pictures (`--png-dir` outside the checkout).
  - With each of the two engines, `--hidden --frames 3000 --window 1920x1080 --present uncapped --gpu-timers` on
    `assets/scenes/AllPasses.scene`. Report the frame time, the `[Gpu]` total and the frame wait of both. There is no pass mark:
    the question is whether the frame time dropped where the card is the slower side.
- **Check 9's 8.3 ms in the default mode.** The cloud found no wait of the engine's that gives it; images coming back once a
  refresh, two of them to each refresh of the 60 Hz panel, would. That is a guess until measured. **Only if the owner agrees**
  to set the panel to 144 Hz and back to 60: three runs of `--frames 3000 --window 640x360 --max-fps 1000`, one with
  `--present uncapped`, one with `--present vsync`, one with neither. In the default run, about 3.5 ms means the guess holds and
  the engine is fine; about 8.3 ms means something else holds it at 120; report any other number as it is.
- **Files left in the checkout.** `git status --short --ignored` before and after `ctest`: the three files the second report
  named should not appear.
- **One MP3 decoder** (`UPGRADING.md`, "Windows decodes MP3 with dr_mp3"). Windows now plays a loose MP3 with the decoder
  every other platform uses; the cloud could only try it under Wine.
  - `ctest --test-dir build -C Release -R "test_audio|test_packedassets" --output-on-failure -V`. Pass: 0 failures (55 and 1
    before). Keep the lines `Media Foundation N frames, dr_mp3 N` from `test_audio` and the one `test_audiotransport` prints.
  - `test_audio.exe --mp3-dir` again on Penumbra's sound folder (and Magic Portals' if it holds audio by now): no `FAIL` line.
  - Penumbra's `test_pn_audio` with `engine\` at the new tip, as check 3 does. Pass: the same verdict as at the pin. It compares
    lengths within 0.1 s; report the difference if it fails.
  - **You:** play a looping track and a few effects in Penumbra built with `engine\` at the new tip (at its pin a game still
    uses the old decoder), and in Magic Portals the same way if its audio is on this PC. Each starts a few hundredths of a
    second earlier or later than before. Say if anything sounds wrong.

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
| GPUs, in Vulkan order | **0:** Intel Iris Xe, driver 31.0.101.3729 (2022-10-03; first written as 2022-03-10, see the second run below), Vulkan 1.3.227. It drives the panel (1920x1080, 60 Hz; the display reports a 144 Hz maximum). **1:** NVIDIA GeForce RTX 3060 Laptop, driver 621.01 (WDDM 32.0.16.2101, 2026-10-19), Vulkan 1.4.357, 6 GB |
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
one's last fetch on 11 December: Penumbra by 61 commits, Magic Portals by 125). **HUSK (the repository `Test-Game`): NOT CHECKED in this first run (it was checked later: see the second run at the foot).** Only a stale clone is on this PC, `D:\Test Game` (HEAD of 10 July, the Rust original; the Supersonic port of HUSK is only in its older fetched refs, and the remote's `main` is newer), so I did not build or test it.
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
  comments); none names a file with a non-ASCII letter. Magic Portals has none. **HUSK: scanned in the second run at the foot** (the scan above is Penumbra's and Magic
  Portals' only).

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
6. The Intel graphics driver here dates from October 2022 (first written as March; corrected in the second run below). Should I update it? (Nothing is installed without your word.)
7. `C:\scratch` is left empty on this PC (the folders under it are deleted; the tool refused to delete `C:\scratch`
   itself). What I made by hand is under `D:\sv`: the clone, three worktrees, the build folders, the logs (`D:\sv\logs`) and
   the replay files. The test programs themselves also leave folders on `C:` as they run: about 67 folders named
   `supersonic*` or `ss_*` under `%TEMP%`, and `%APPDATA%\Supersonic Override Test`; I did not clean those. Check 7's slot rows
   wrote under `%TEMP%\s20r2`, which no longer exists.

## Results, second run: "Changed since the first report", engine `34b102b`, Windows 11, RTX 3060 laptop, 30 December 2026

The same laptop and toolchain as in "The machine" above (re-read before this run: Windows 11 Pro 10.0.26300, NVIDIA 621.01, Visual
Studio 2022 17.14.47 / 17.14.38010.16, MSVC 19.44, CMake 3.31.6). `claude/beautiful-cray-qs85oy` had moved from `790f9abb` to
`34b102b77b9c5ed6b2b66ce5cf10c2ca2be07b01`; I fast-forwarded `local-verification-windows` onto it (it already held my last report
commit) and tested that commit. A fresh `build` folder (the old ones are kept as `build-790f9abb` and `build-validate-790f9abb`):
`cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF`, then Release (15 min 49 s) and
Debug (9 min 17 s), both **exit 0 with 0 compiler warnings and 0 errors**. `git status -- assets/shaders` and `git status` of the
whole tree were empty after each build, after each of the two full `ctest` runs and after checks 9, 15 and 8 (they were not saved
after the later package runs and the `-V` run of the skipped tests; the tree was clean when I finished, apart from this file).
Nothing was installed. Raw logs: `tip-*` (and `check3tip-*` for the games) in `D:\sv\logs`. The runs that measure time (checks 9, 15
and 8) ran one after another on an idle machine (CPU load 0 percent, power plan Balanced), with no build or test running beside them.

**Correction to the machine table.** The Intel graphics driver is dated **3 October 2022**, not 10 March 2022 as written above. I
took the first date from `Win32_PnPSignedDriver`, which gives `2022-03-10`. Two other sources, `Win32_VideoController` and the
registry's `DriverDate` (`10-3-2022`, month first, as the NVIDIA entry `10-19-2026` shows), say 3 October; I take it that the first has day
and month swapped. Item 6 of the first list is corrected in the same way.

### Result by bullet of the section

**Checks 1 and 13, `test_lookup` and `test_shaderlock`: PASS** (both were failing before).
- `ctest --test-dir build -C Release`: 155 tests, **145 passed, 2 failed, 8 skipped**, in 3 min 55 s. `-C Debug`: the same, in 27 min
  56 s. (ctest's own summary line says "99% tests passed, 2 tests failed out of 155", which counts the 8 Skipped as passed; they are NOT
  CHECKED, below.) Before (`790f9abb`) it was 143 passed, 4 failed, 8 skipped. The two that still fail are the known MP3 pair, with the
  same counts as before: `test_audio` **55 of 3101** checks and `test_packedassets` **1 of 138**. Nothing else failed; no test timed out.
- `test_lookup` now compiles with MSVC (Release and Debug, `-DSUPERSONIC_WERROR=ON`, and without `/Zc:preprocessor`, which the build does not
  pass) and passes: 151 checks, 0 failures. The cloud changed the source, not the build: `tests/test_lookup.cpp` now names the raw string in a
  `const std::string` before the `CHECK` instead of writing it inside the macro argument (a 3-line diff; the string and the assertion are the same).
  So the first run's finding stands for any other raw string with a backslash-quote inside a macro argument. The first list's item 1 is fixed.
- `ctest --test-dir build -C Release -R "test_shaderlock|test_lookup" -V`: `test_shaderlock: 385 checks, 0 failures` (it was 6 of 297
  failing). Developer Mode is on here, and the output has **no `NOT RUN` line and no `SKIPPED:` line**. `test_shaderlock` also passed in the
  Debug run (that run had no `-V`, so no count). The first list's item 2 is fixed. **On the count:** the commit message of `10a8a8e38` says 390
  checks on CMake 3.20.5, 3.31.6 and 4.3.1, but the tested commit is `34b102b`, and `720e9c6a1` changed the script in between (3 checks
  that run everywhere and 3 that run only off Windows and macOS). A count made by reading `tests/shaderlock/run_shaderlock_test.cmake`
  (an independent reviewer's; I re-read only the Windows-only groups, and nobody ran the script to count) gives 17 checks in the groups that
  run only off Windows and 9 in the Windows-only ones (junction, capitals, trailing period; 3 each), and
  390 - 17 + 9 + 3 = 385, which is what I got. So I have no reason to think a check is missing here; a Linux run of the tip should
  give a different number from 390.
- The same 8 tests are Skipped in both runs, as before, and their reasons are the same case for case (read with `-V`, Release):
  `test_netsock` 1 case, `test_userdata` 3 (read-only folder, full disk, a writer killed half way), `test_savegame` 5,
  `test_audiospatial` 2 and `test_audiotransport` 2 (the machine has a real audio device), `test_hotreload` 1 (a read-only
  folder), `test_textshaping` 3 (no `dlopen`), `test_orderindependence` 2 (the pinned digest is libstdc++'s). Those cases are
  NOT CHECKED. `B2.05`'s other suites (`test_simdriver`, `test_gameruntime`, `test_packaging`, `test_scriptabi`, `test_platform`)
  passed in both configurations.
- Check 13, agent part, again with the tip build (exit codes read at the console; the saved logs have none, but all end with a normal
  shutdown): `SupersonicEngine.exe --package "D:\sv\tmp\tip\pkg é test" --package-scene assets/scenes/MainScene.scene` printed
  `"ok":true` with 144 files (9,752,258 bytes), exit 0, and the package holds `GameScripts.dll` with `"ScriptPlugin": true` in its
  manifest. From another folder, `--frames 300` exit 0 and `supersonic.log` says `Running as a packaged game`; a copy run with
  `--frames 120`: exit 0, `[HotReload] loaded GameScripts.dll with 27 script(s) (reload #1)`, 27 `Registered plugin script` lines. A copy
  with the key removed: exit 0, no scripts, and the one warning that names the key. The Program Files case is still NOT CHECKED, and
  `test_hotreload` is still Skipped.

**Temporary folders: the engine's suites leave nothing in `%TEMP%` or `%APPDATA%` now; Magic Portals' suite still does, and three
engine tests leave files in their working folders.**
- Before the run I deleted the old entries the section names: **289 entries in `%TEMP%`** (`supersonic*`, `ss_*`, `hp11_*`; 142
  folders and 147 files, 47.8 MB, all made on 30 December between 10:53 and 14:51, so by my own first run; these figures are from my notes,
  no list of them was kept) and `%APPDATA%\Supersonic Override Test`. I did not separate how many of the 289 came from the engine's
  suites and how many from Magic Portals' `test_mp`, whose folders (`supersonic-test-mp-*`) also match `supersonic*` and which ran three
  times in the first session. I then took a list of the names in `%TEMP%` (25 entries) and a recursive snapshot (path, size, time) of
  `%APPDATA%\Supersonic`, `Supersonic Engine`, `Magic Portals` and `Penumbra`.
- After the **Release** `ctest`: `%TEMP%` held exactly the same 25 entries (0 new ones, so none named `supersonic*`, `ss_*` or
  `hp11_*`), `%APPDATA%\Supersonic Override Test` was not made again, and the snapshot of the four folders had 0 differences. After the
  **Debug** `ctest` I saved only the list of names in `%TEMP%` (the same 25) and in `%APPDATA%` (unchanged), not a recursive snapshot;
  the four folders' contents at the end of the day equal the first snapshot. A comparison of names cannot show that a suite re-used one
  of the 25 names, and two of them are caches that the suites do write to and that existed before: `shader_validation_cache.bin` (the
  Vulkan validation layer; rewritten during the Debug run) and `hsperfdata_<user>` (the JVM, touched by the Java suite). The other
  23 are Adobe, Windows, MSBuild, Firefox, WinGet and Defender files and my own scratch files.
- **Files that the Debug `ctest` left in the checkout, not in `%TEMP%`,** and that `git status` does not show because
  `.gitignore` has `/test_*_tmp*`: `test_finite_prefab_tmp.prefab` and `test_persist_on_load_tmp.prefab.plain` in the checkout root
  (made while `test_serialize` ran) and `build\tests\test_sm_switch_dial_tmp.scene` (made while `test_scenemanager` ran). I did not
  look into why they stay; I left them where they are (the checkout also holds the ignored `cache/`, `heightmap_out/` and `imgui.ini`, which I take to be from test runs of the first session).
- **Magic Portals' own suite, `test_mp.exe`, leaves folders in `%TEMP%`:** after the five game runs (HUSK twice, Magic Portals twice,
  Penumbra once), the package runs and the `-V` run, `%TEMP%` held 126 entries that were not in the baseline: 120 named
  `supersonic-test-mp-*` (by name 96 folders and 24 `.json` files) and 6 files of mine. By my notes at the time, 47 of the 120 date from the first
  `test_mp` run and 73 from the second, and together they were about 41 MB (the list I kept has names only). HUSK's suites do not
  use `%TEMP%` at all; Penumbra's do, and left no entry. I deleted these entries (they were mine, from today). This is a finding in
  the game, not a failure, and nothing in the section asked about it.

**Check 3, Magic Portals: BUILDS with the engine at `34b102b` and passes everything that ran; 46 of its 103 suites are NOT CHECKED
(they need files this PC does not have).** The scratch clone is the one the first "Check 3 again" made at 14:40 (`main` `8db9282d`, not
fetched again; `git ls-remote origin main` now still says `8db9282d`; it records engine `97e86acc`). Each build started from an empty
`build` folder, one after the other, with `D:\sv\games2\mp_build2.bat`, a new wrapper with the same steps as the earlier `mp_build.bat`
(VS 2022, `GLSL_COMPILER=OFF`, because `tools\parity\port_build.bat` still names VS 18 BuildTools and `C:/VulkanSDK`) that takes its build
arguments from an environment variable. The second build used `-- -k 0`, so that every error would be listed.

| Engine | Build | `test_mp` |
|---|---|---|
| `97e86acc`, the game's own | exit 0, 9 min 46 s | 103 suites, **57 passed, 46 skipped, 0 failed**; `test_mp_timebase` 319 checks, 0 failures |
| `34b102b`, the tip | **exit 0, 11 min 16 s, 0 compile errors** (the last step, `[570/571]`, links `test_mp.exe`) | **the same**: 57 passed, 46 skipped, 0 failed; `test_mp_timebase` 319 checks, 0 failures |

- The two errors of the last time (`core/FrameRateControl.hpp` missing, `LaunchOptions::AllowsFrameCap` missing) are gone, because the engine commit the game records, `97e86acc`, is now an ancestor of `34b102b` (checked with `git merge-base --is-ancestor`; the merge `0ead8eb75` brought in its frame-rate control). So the two engines compared here are not unrelated: the tip holds everything in `790f9abb` and the game's own pin (`97e86acc` is
  one of the 12 commits since `790f9abb`), plus the other 11, which include the merge and the test fixes. The two test files that would have failed
  on the same header (`tests/test_mp_framerate.cpp`, step 557, and `tests/test_mp_langlayer.cpp`, step 565) build too:
  `test_mp_framerate` ran, 206 checks, 0 failures (with both engines); `test_mp_langlayer` is one of the 46 skipped. The only warning
  is the engine's `D9025` (14 own, 15 tip). Every build also prints `'vswhere.exe' is not recognized` and CMake's `No GLSL
  compiler found`.
- The complete `test_mp` output of the two runs is the same line for line (checked with `diff`, after leaving out timings), except
  that one log line, `LevelBuilder: wall was built again while its first body still stood`, comes at a different place.
- **What is NOT CHECKED:** both runs skip the same 46 suites for the reasons given in "Check 3 again" above (43 need the converted
  levels `out\levels`, 11 also `chapters.json`, 5 the original's `reference\extracted`), and 16 of the 57 suites that passed ran only in
  part. "0 failed" holds for the other 41 in full and for the parts of those 16 that ran.
- **The `test_mp_timebase` question:** `main`'s test passes with the engine at `34b102b` (319 checks, 0 failures), and with its own
  engine. But 7 of its cases were skipped here (`level0a`, `level0b`, `level7a`, `level11b`, `level23a`, `EveryMaterialIsItsEntsOwn`
  and `NoLooseBodyOfAnyLevelCreepsAtRest`, which need the converted levels or the original's entities), so what passed is the synthetic crate, barrel and stone
  cases (a stone turning round 1.31 units into the floor, a crate at 0.000 units a second); the census of real levels for "a box at rest
  that walked" did not run. The first run's four failures were on the older game checkout with `790f9abb` (that pairing built then). `main` with
  `790f9abb` did not build in the second run, and I did not try it again, so I cannot say whether `main`'s test would have passed
  there. The section's explanation (two physics defects fixed since, and a test that now expects the new behaviour) fits what the test
  file says (it calls the old test a tripwire that fired when the friction was fixed, and it now pins the bounce gap to `-8.0 .. 0.5`); I cannot
  check that Linux gives the same numbers.

**Check 3, HUSK: PASSES with its own engine and with `34b102b`; one compiler warning in the game; one case of one suite needs an audio
device and did not run.** The earlier "NOT CHECKED" for HUSK is replaced by this. A new clone (the only new one of the second run) of
`https://github.com/IvanCvetanovic/Test-Game.git`, `main` = `812d4ece` ("Fix six problems in the escape mission", 30 December; `git
ls-remote` still says `812d4ece` at the end), not the stale copy at `D:\Test Game` (untouched). The port is in `supersonic/`, and the
game records engine `1a051282` (the engine's `main`, as Penumbra does) in the submodule `supersonic/engine`. `supersonic\build.bat` names
VS 18 BuildTools and `C:/VulkanSDK/1.4.357.0/Bin/glslc.exe`, so I used `D:\sv\games2\husk_build.bat`, outside the clone, with the same
steps (Ninja, Release, validation on, `cl`, VS 2022, `GLSL_COMPILER=OFF`).

| Engine | Build | `ctest --test-dir supersonic\build` |
|---|---|---|
| `1a051282`, the game's own | exit 0, 2 min 17 s (220 steps) | **11 of 11 passed, 0 failed, 0 skipped** (53 s) |
| `34b102b`, the tip | exit 0, 5 min 43 s (442 steps) | **11 of 11 passed** (74 s) |

- The eleven are `test_husk_foundation`, `scenarios`, `rules`, `crowd`, `layer`, `shell`, `fx`, `escape`, `husk_autoplay_first_light`,
  `husk_autoplay_heartwood` and `husk_layout_escape`. The check counts of the eight suites that print them are **the same with both
  engines**: crowd 32, escape 875, foundation 84, fx 1018, layer 10754, rules 395, scenarios 154, shell 1922, all with 0 failures.
  The autoplay lines match too (`first_light` won in 4.3 minutes and `heartwood` in 5.0, on `normal`; the escape layout has 0
  problems; the scripted escape's timeline, `outcome@2082` (1.8 minutes), is the same). **One measured value differs:** `test_husk_shell`
  prints for its 30-second battle mix `peak 0.82, RMS -18.1 dB` with `1a051282` and `RMS -18.0 dB` with `34b102b`, no check changed and I did
  not look into why; so "the same" means the same results and counts, not byte-identical output.
- ctest reports no skipped test, but `test_husk_shell` holds one silent opt-in case, `testTheEnginePlaysIt`, which returns at once unless
  the variable `HUSK_AUDIO_DEVICE` is set (it plays through the engine's audio device); it was not set, so that case is **NOT CHECKED** here.
- **A compiler warning in HUSK's own code, in both builds:** `supersonic\game\HuskScreens.cpp(490): warning C4127: conditional
  expression is constant` (MSVC suggests `if constexpr`; the line is `if (kCampaignMissions > 1)`, and `kCampaignMissions` is 1). HUSK's README
  says the build "must finish with no warnings" except the engine's `D9025`. I saw this with MSVC 19.44 from VS 2022; I could not
  try the Build Tools 18 that the README names. I did not change it. D9025 shows 14 times (own) and 15 (tip).
- **The file-name scan (the `UPGRADING.md` note), which I had not done for HUSK:** none of its 1,584 tracked files has a non-ASCII
  name; it has no scene, prefab or material files (its data is 160 `.ron` files and one `.json`); 96 of those 161 data files hold non-ASCII
  characters, but no quoted string in any of them has one (the first I looked at is a comment line), so none names a file. The files that are not
  valid UTF-8 are binaries (`.png`, `.wav`, `.glb`, `.jpg`, `.ttf`, one `.pyc`); no text file is.
- `git status` of the copy: nothing for the first pass; ` M supersonic/engine` (the moved pin) for the second.

**Check 3, Penumbra, extra (the section did not ask for it): PASSES with the engine at `34b102b`.** The first run's scratch clone
(`main` `d4725eaf`, 14:40, not fetched again; `git ls-remote` still says `d4725eaf`) with the engine at the tip: build exit 0 (4 min 44 s),
`test_pn_all` 17 suites, **17 passed, 0 failed, 0 skipped** (35.4 s). The per-suite check counts are the same as in the first run's
logs for its own engine and for `790f9abb` (`test_pn_render_hud` 15443 checks, 0 failures); I did not repeat the own-engine pass in this
run. D9025 15 times, no other warning.

In all five game runs nothing was committed or changed in a game: each scratch copy under `D:\sv\games2` shows at most the moved
`engine` pin.

**Check 8, sound, agent part: PASSES with the corrected pattern; the "You" items are NOT CHECKED.**
- `test_audio.exe --play assets\audio\ambient.wav 600 0 loop`: stopped after 600.01 s, `XAudio2 output device ready (48000 Hz, 2
  channel(s), 3 x 480 frames)`, 1 voice, peak 1, 0 stolen, 0 refused, exit 0. `Select-String -Pattern "output ran dry \d+ time"`
  gives **0 matches** (the old pattern, `ran dry`, still matches the closing sentence once). To show that the new pattern can fail,
  a made-up line `The XAudio2 output ran dry 3 time(s) in total.` in a temporary scratch file (since deleted) does match it.
- `SupersonicEngine.exe --frames 600 --scene assets/scenes/MainScene.scene --audio-stats`: `backend xaudio2, 48000 Hz, 2
  channel(s)`, `stream 684 callbacks, underruns 0, glitches 0, latency 45.0 ms`, exit 0.
- `test_audio --mp3-dir` on Penumbra's `soundfx` folder: 16 decoded, 0 failed, 12 with a length finding, worst 2291 frames =
  51.95 ms, under the 100 ms limit (the same numbers as the first run).
- NOT CHECKED: Magic Portals' own MP3s (its repository holds no audio), and everything that needs ears. `audio_listen_host.exe
  stream` was not run: the section did not ask for it again and its default is a ten-minute loop, but it prints underrun counts and an
  exit code that could be read without ears, and Penumbra's 120-second `fase.mp3` was at hand.

**Check 9, window, mouse and screen: THE LIMITER PASSES; the default mode is unchanged at 8.3 ms; the "You" items and
`--cursor-mode confined` are NOT CHECKED.** Release, `--frames 601 --window 640x360`, the commands of the corrected section:

| Command | `Frame limit` line, mean frame | Against the pass band |
|---|---|---|
| `--max-fps 60` | 601 frames in 10.000 s, **16.667 ms** | 16.66 to 17.17: **pass** |
| `--max-fps 144 --present uncapped` | 601 frames in 4.167 s, **6.944 ms** (a second run: 6.944) | 6.94 to 7.29: **pass** (the limiter's test) |
| `--max-fps 144`, default (Mailbox) | **8.316, 8.323, 8.305 ms** (4.989, 4.994 and 4.983 s) | no band now; recorded. The first run gave 8.313, 8.369 and 8.325 |
| `--max-fps 200` and `240`, default | 8.296 and 8.344 ms | recorded |

- The default-mode lines the section asks for: `Present modes offered: Fifo, FifoRelaxed, Mailbox, Immediate (and 1 the engine does not
  use). Asked auto, using Mailbox.`, `Present Mode: Mailbox (Triple Buffering)`, `Swapchain created successfully with 3 images
  (640x360, B8G8R8A8Unorm)`. The profiler's rows over the 601 frames of the three default 144 runs: `Frame Wait` median **0.0113, 0.0075 and
  0.0119 ms**, worst **15.14 ms** (frame 474), **18.12 ms** (frame 13) and **14.89 ms** (frame 244); `Scene Record` median **0.0933 ms**
  (worst 1.62 ms, frame 1) in the first. For comparison the `--max-fps 60` run has a `Frame Wait` worst of 0.29 ms, and the uncapped run a
  median of 0.0054 ms and a worst of 9.72 ms. The `Frame limit` line also reports `calibration 0.85 ms, spinning no`.
- What this shows and what it does not. The limiter makes the frame time 6.944 ms (144 a second) as soon as the present mode is
  Immediate, and in the default Mailbox mode the frame stays at about 8.3 ms (120 a second) for limits of 144, 200 and 240 alike, so the
  8.3 ms does not come from the limiter. The profiler prints only a median and a worst frame for each zone, while 8.3 ms is a mean, so
  these rows cannot show where the time goes: the medians of all zones add up to about 0.56 ms, but a sum of medians is not a budget for a
  mean. `Frame Wait` covers the fences and the image acquire (which can block on presentation), `Scene Record` runs to the end of the
  frame and includes the submit and the present (`Profiler.hpp`, `VulkanRenderer.cpp`). The worst `Frame Wait` values of 15 to 18 ms are
  about one 60 Hz refresh; 8.33 ms is half of that, and the panel is the Intel GPU's at 60 Hz. That fits an acquire that waits for a whole
  refresh on about every second frame (two frames per refresh), with the NVIDIA GPU's frames reaching the screen through the Intel GPU,
  but it is a reading and **I did not establish it**: a per-frame log of `Frame Wait` would show it.
- The default-mode number did not move between `790f9abb` and `34b102b` (8.316, 8.323, 8.305 ms against 8.313, 8.369, 8.325; the
  spread between runs is larger than the difference). That is expected, because that frame is longer than the 6.944 ms interval and the
  late-frame make-up can only shorten a wait, so these runs say nothing about the make-up.
- Not run: `--scene assets/scenes/MainScene.scene --cursor-mode confined` (it needs a person), 125 and 150 percent scaling,
  fullscreen, mouse look.

**Check 15, loading the next level ahead of time: PASS as the section now writes it** (`level_change_host.exe --scene
assets/scenes/MainScene.scene --frames 420 --fixed-step --window 1280x720`, `SUPERSONIC_LEVEL_HOST_PREPARE=1`, `SUPERSONIC_LEVEL_HOST_CLIP` set).
- `.mp3`, Penumbra's `fase.mp3` (120.047 s): exit 0, `the new level appeared in frame 240`, `decode cache: 31 requested, 25 taken (0
  waited for), 8 misses, 3 shared requests, 0 failed decodes held`, and `[AudioEngine] Loaded D:\sv\games\penumbra\extracted\app\soundfx\fase.mp3
  (2ch, 44100 Hz, 16-bit, 120.047s)`. **With `--fixed-step` the 420 frames now reach the level change** (the first run, without it, ended
  near tick 210); the first list's item 5 is answered by the corrected command, not by a change in the engine.
- `.ogg`, `fire.ogg` (20.062 s): the same, new level in frame 240, 0 failed decodes held, `[AudioEngine] Loaded ...fire.ogg`. The `.flac`
  of row W4.210 was not run again (the row of the section is W4.208).
- **Control:** a plain-text file named `not-really.ogg` gives exit 0 and the new level in frame 240 as well, but **no `Loaded` line**,
  `[AudioEngine] D:\sv\tmp\not-really.ogg is not an Ogg file` and `1 failed decodes held` (24 taken, 9 misses). So the new pass condition
  (the `Loaded <that file>` line and `0 failed decodes held`) can fail, which the old one (`[AudioClip]`) could not. I did not hear
  that the clip plays in the new level.

### Things for the owner, after this run

Fixed since the first list: item 1 (`test_lookup` compiles), item 2 (`test_shaderlock`: 385 checks, 0 failures), item 5 (check 15's
command, corrected with `--fixed-step`, now reaches the level change), the build break of Magic Portals with the engine (item 3, first
half), and the engine suites' leftovers in `%TEMP%` and `%APPDATA%` (item 7, first half; two full `ctest` runs add 0 entries). Still open:

1. **HUSK:** `supersonic/game/HuskScreens.cpp:490`, MSVC warning C4127 (`if (kCampaignMissions > 1)`); the README promises a build
   without warnings.
2. **Magic Portals' `test_mp.exe` leaves about 120 `supersonic-test-mp-*` entries in `%TEMP%`** (about 41 MB after two runs), and three engine
   tests leave git-ignored files in the checkout (`test_finite_prefab_tmp.prefab`, `test_persist_on_load_tmp.prefab.plain`,
   `build\tests\test_sm_switch_dial_tmp.scene`).
3. **Check 9, default mode:** with `--present uncapped` the limiter gives 6.944 ms at 144 (pass). In the default Mailbox mode 144, 200 and
   240 all give about 8.3 ms. Is that 8.3 ms expected for this laptop's present path, or something to look into? The cause is not
   established (see above).
4. `test_mp_timebase` on the older checkout with `790f9abb` is still unanswered for `main`'s version of the test (that pairing does not
   build); with the tip it passes, but its level and census cases are skipped here.
5. `tools\parity\port_build.bat` (Magic Portals) and `supersonic\build.bat` (HUSK) still name VS 18 BuildTools and `C:/VulkanSDK`;
   Penumbra's `tools\build.bat` finds this PC's VS 2022 and needs no change. All three print `'vswhere.exe' is not recognized`.
6. `test_audio` (55 of 3101) and `test_packedassets` (1 of 138) still fail on the MP3 difference, with the same counts as before.
7. The Intel graphics driver is from October 2022 (corrected above). Should I update it? (Nothing is installed without your word.)
8. Still empty on this PC: `C:\scratch` (the tool refused to delete it). The folders `D:\sv` (worktrees, builds, logs) and
   `D:\sv\games2` (the scratch clones of Penumbra, Magic Portals and HUSK) are mine to delete when you say so.

NOT CHECKED in this run: Magic Portals' 46 skipped suites and the skipped cases inside 16 others (no converted levels,
`chapters.json` or `reference\extracted` on this PC), including `test_mp_timebase`'s level and census cases; HUSK's
`testTheEnginePlaysIt` (no `HUSK_AUDIO_DEVICE`); the cases of the 8 Skipped engine suites; Magic Portals' own MP3s; `audio_listen_host`;
the `.flac` clip of check 15 and whether any clip is audible in the new level; `--cursor-mode confined` and the other "You" items of
checks 8, 9, 10, 12 and 14; the two-machine halves of checks 5 and 11; the Program Files case of check 13; and `main`'s
`test_mp_timebase` with the engine at `790f9abb`.

## Results, third run: "Changed since the second report", engine `d85c22722`, Windows 11, RTX 3060 laptop, 31 December 2026

The same laptop and toolchain as in "The machine" above (re-read before the run: Windows 11 Pro 10.0.26300, NVIDIA 621.01, Visual Studio
2022 17.14.47, MSVC 19.44, CMake 3.31.6; `Get-HotFix` lists nothing installed since 30 December; on AC power, power plan Balanced, panel
1920x1080 at 60 Hz). `claude/beautiful-cray-qs85oy` had moved from `34b102b` to
`d85c22722b6d2e0b05c14234544f72ac0450d58a`; I copied `build\Release` to `D:\sv\engine-34b102b` first, as the section says (6 files,
`SupersonicEngine.exe` SHA-256 `7BDCA0E1...`, the same as the source), then fast-forwarded `local-verification-windows` onto the tip
(it already held my last report commit) and tested that commit. Everything in this section was run on that commit.
A fresh `build` folder (the previous one is kept as `build-34b102b`):
`cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF`, then Release (17 min 15 s) and Debug, both
**exit 0 with 0 compiler warnings and 0 errors** (`StopOnFirstFailure=false`, so a failure would have listed every error). **The Debug build was
stopped part-way by Claude Code itself (its message said the system was low on memory; 16 GB machine, about 8 GB free when idle; these two facts are from the session, not from the logs) and I did not
restart it until the owner said yes; it was resumed with `--parallel 3` instead of 6 and finished in 1 min 55 s, exit 0, 0 warnings in
both logs.** `git status -- assets/shaders` and `git status` of the whole tree were empty after the Release build, the resumed Debug build and both full `ctest` runs (the stopped first Debug build and the `-V` reruns were not checked), and
at the end. Nothing was installed. Raw logs: `r3-*` in `D:\sv\logs`. The runs that measure time ran one after another with nothing else
running on the machine (the two frame-time sets followed each other; the GPU read 74 to 87 degrees C before the runs of the second set and I have no reading for the first; see below).

The work ran on 31 December in two parts, 00:11 to 00:52 and 10:02 to 11:12; the nine hours between them were spent waiting for the owner's
answer to two questions (the Debug build, and the 144 Hz item). Where a result differs between the two parts, it says so.

### Result by bullet of the section

**Check 13, a folder the player may not write: PASS, with the old behaviour reproduced as the control.**
- A fresh package from the new Release build (`--package "D:\sv\tmp\r3\pkg é test" --package-scene assets/scenes/MainScene.scene`:
  exit 0, `GameScripts.dll` in it, the packaged `SupersonicEngine.exe` byte for byte the build's, SHA-256 `6BBAA96F...`). Three
  copies of it or of the old one: (a) the new package, folder writable; (b) the new package after
  `icacls <folder> /deny "<user>:(WD,AD)"`; (c) a copy of the OLD package (the `34b102b` build's) after the same deny. Before each run
  I tried to create a file in the folder (only with the deny in place, for (b) and (c); (a) was not probed): it failed (`False`), and after `icacls <folder> /remove:d "<user>"` it worked
  again (`True`); the removal is in a `finally`.
- (b), the new engine, run from that folder with `--frames 120`: exit 0, the log has
  `[HotReload] no file can be made in D:\sv\tmp\r3\new-deny, so the plugin is loaded from where it is and will not be reloaded.` and
  `[HotReload] loaded GameScripts.dll with 27 script(s) (reload #1).`, 27 `Registered plugin script` lines, **no `No script named`
  line**, no `still locked` line. (a) gave the same without the first line.
- (c), the old engine under the same deny: exit 0, **no script loaded** (0 `Registered plugin script` lines) and
  `[HotReload] plugin is still locked by another process; will retry`, which is the failure the section describes. So the setup does reach the code
  path the fix is in.
- `ctest --test-dir build -C Release -R test_hotreload -V`: **`test_hotreload: 245 checks, 0 failures`**. The cases for a copy that cannot be
  made RAN on Windows: the log has `no file can be made in ...\copy_blocked`, `...\copy_blocked_wrong`, `...\copy_blocked_then_not` and
  `...\refused_after_blocked` (and a reload in a folder named `one_copy_blocked`). The suite still ends **Skipped** (ctest status), for 1
  case that is NOT CHECKED: "a file can be made in a folder whose read-only attribute is set (Windows does not honour it on a
  folder), so the watching path was not tried against a folder that really is read-only". It was 1 skipped case before, too.
  What I did instead of that case is the `icacls` run above, on an exported game, not the watching path of the test.
- NOT CHECKED: the same game installed under `C:\Program Files` (I made no change under it); the `icacls` folder is the stand-in the
  section asks for.

**Two frames in flight: check 4 PASS and clean under synchronization validation; pictures identical; no drop in frame time seen
(the card was not the slower side in the first set of the section's own command, and in a heavier picture of mine the numbers do not separate the
two engines from the heat of the laptop).**
- `git diff --stat 34b102b d85c22722 -- assets src/renderer`: 3 files, all in `src/renderer` (`ImageFrames.hpp` new, `VulkanRenderer.cpp`,
  `.hpp`); **no asset, shader or scene changed**, so the old engine run from the new checkout reads the same files as the new one. All 54 timing
  logs (both engines) say `Swapchain created successfully with 3 images` and `Sync primitives created (2 frames in flight, 3 images)`,
  the case the fix is about.
- **Check 4, Debug build, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 ctest --test-dir build -C Debug -L device -V`, four
  times** (plain; with `VK_LAYER_VALIDATE_SYNC=1`; with `SUPERSONIC_TEST_VULKAN_1_0=1`; with `SUPERSONIC_TEST_COMPACT_SCENE=1`, each
  cleared before the next): every time `test_device` and `test_gpupass` **Passed, none Skipped**, 2 lines
  `validation: active, 0 error(s) reported`, 0 `SYNC-HAZARD`, 0 `VUID`. 51 to 54 s for `test_device` and 15 to 24 s for `test_gpupass`.
- **The control for the sync run** (the repository defines it, `tools/check.sh`): `SUPERSONIC_TEST_SYNC_HAZARD=1` with
  `VK_LAYER_VALIDATE_SYNC=1`: `test_device` exits 0, the log holds `SYNC-HAZARD-WRITE-AFTER-WRITE: vkCmdFillBuffer() ... ` and
  `synchronization hazard control: 1 validation error(s) reported for one deliberate hazard`. The same run without `VK_LAYER_VALIDATE_SYNC`
  **fails** (ctest `Failed`, 1 failure) with `synchronization validation did not report a deliberate write-after-write hazard`. So the layer here honours the
  switch for a `test_device` run; the engine runs's own logs do not show that it was set.
- `VK_LAYER_VALIDATE_SYNC=1 build\Debug\SupersonicEngine.exe --fixed-step --frames 120 --present vsync,uncapped --scene assets/scenes/AllPasses.scene`:
  exit 0, `Clean exit with validation active`, 0 `SYNC-HAZARD`, 0 `VUID`. Then the same on `assets/scenes/MainScene.scene` with
  `--present uncapped --frames 600`, **once with `--fixed-step` and once without** (the section's line does not say): both exit 0,
  `Clean exit with validation active`, 0 `SYNC-HAZARD`, no validation error. The Debug logs' only `[Validation]` lines are loader messages
  about a third party's layer (`GalaxyOverlayVkLayer`... "does not conform to naming standard"), not errors of the engine's.
- **`fixtures.py diff`, Release, `34b102b` against `d85c22722`: 20 of 20 identical, exit 0.** As a control, the same command with the old engine as both
  sides gave 20 of 20 identical too (the harness is not noisy today; the `finishing` fixture that differed in an earlier wave did not).
  No `--png-dir` pictures were kept because nothing differed.
- **Frame time, `[Gpu]` total and frame wait of both engines**, `--hidden --frames 3000 --window 1920x1080 --present uncapped --gpu-timers`
  on `AllPasses.scene`. The engine prints no frame time with no limit, so I took it by wall clock: the time of a 6000-frame run minus
  that of a 3000-frame run, divided by 3000 (this takes out start-up and shut-down; start-up varies by about a second, so one
  such number is good to about 0.3 ms). Old and new were run in pairs, three pairs with the old engine first and three with the new
  engine first. `[Gpu]` total and frame wait are the profiler's medians from the 3000-frame run (frame wait is "Frame Wait", which
  covers fences and image acquire). All values:

  | pair (first runner) | frame time old / new (ms) | `[Gpu]` total old / new (ms) | frame wait old / new (ms) |
  |---|---|---|---|
  | 1 (old) | 0.856 / 0.703 | 0.599 / 0.599 | 0.0054 / 0.0054 |
  | 2 (old) | 1.191 / 1.027 | 0.584 / 0.599 | 0.0070 / 0.0063 |
  | 3 (old) | 1.290 / 0.890 | 0.587 / 0.609 | 0.0067 / 0.0059 |
  | 4 (new) | 1.148 / 1.315 | 0.948 / 1.180 | 0.0067 / 0.0068 |
  | 5 (new) | 0.881 / 1.244 | 0.900 / 1.082 | 0.0069 / 0.0071 |
  | 6 (new) | 1.372 / 1.401 | 0.872 / 1.203 | 0.0070 / 0.0066 |

  Three more runs of exactly the section's command (no timing around them): `[Gpu]` total old 0.562, 0.560, 0.576 ms and new 0.566,
  0.579, 0.592 ms; frame wait 0.0070, 0.0070, 0.0067 and 0.0063, 0.0060, 0.0055 ms.
  **Reading it, as far as it goes:** at this size (the engine was in editor mode, so the picture went to the editor viewport target, about 1400x730 pixels after the first frame, not 1920x1080) this scene was not GPU-bound in the first set (the card needed about 0.6 ms, the CPU zones of the profiler add up to about 0.75 ms, 0.43 ms of it the editor UI, and the CPU
  never waits for the card: frame wait 0.006 ms). So there is nothing for
  the change to win here, and the frame time of old and new overlap (old 0.86 to 1.37, new 0.70 to 1.40; mean of the six 1.12 and 1.10). The `[Gpu]`
  total is higher with the new engine in all nine pairs I have (by 0.0004 ms to 0.33 ms). I do not know why. One reading I did not test: with two
  frames in flight, the timestamps of one frame can span work of the next. Between pairs 1-3 and 4-6 the 1080p `[Gpu]` total rose from about 0.58 to 0.60 ms to 0.87 to 0.95 ms (old engine) and from 0.60 to 0.61 ms to 1.08 to 1.20 ms (new). `nvidia-smi` before each run of the second set read 74 to 87 degrees C (74 before the first run, 85.5 to 86.7 before the other eleven), 1042 to 1950 MHz, P-states P0 and P3; I took no reading in the first set and did not test whether heat is the cause. In the second set the new engine ran first in each pair and still had the higher `[Gpu]` total, so I cannot say what separates the two engines there.
- **A picture where the card IS the slower side (my addition, not in the section):** the same command with
  `--window 3840x2160 --shadow-maps 4096,4096 --shadow-casters 4,4`. The swapchain was 1924x1061 (1920x1061 for the section's own command) and the engine was in editor mode, so the picture went to the editor viewport target (about 1400x730 pixels), not 4K or 1080p: this is a picture of about 1400x730 pixels with large shadow maps and eight casting lamps. Same method, six pairs (three with the old engine first):

  | pair (first runner) | frame time old / new (ms) | `[Gpu]` total old / new (ms) | frame wait old / new (ms) |
  |---|---|---|---|
  | 1 (old) | 1.995 / 2.206 | 1.675 / 1.901 | 0.217 / 1.137 |
  | 2 (old) | 2.222 / 2.433 | 1.896 / 2.123 | 0.390 / 1.283 |
  | 3 (old) | 2.487 / 2.484 | 2.177 / 2.401 | 0.428 / 1.473 |
  | 4 (new) | 2.086 / 1.533 | 1.665 / 1.578 | 0.188 / 0.391 |
  | 5 (new) | 2.431 / 2.396 | 2.274 / 1.973 | 0.549 / 1.215 |
  | 6 (new) | 2.646 / 2.559 | 2.331 / 2.431 | 0.386 / 1.476 |

  Here frame time is close to the `[Gpu]` total for both engines, so the card is the slower side. **The frame time did not drop in a way I can
  separate from the heat**: the new engine was slower in pairs 1 and 2, equal in 3 and faster in 4, 5 and 6 (means 2.31 old, 2.27 new), and the
  second runner of a pair was the slower one in five of the six pairs here (in the 1080p table the second runner was the faster one in all six, so the sign of old against new there follows the order, not the engine), which fits a warming GPU but I did not test that. **The frame wait is larger with the new engine in all six pairs**
  (new 0.39 to 1.48 ms against old 0.19 to 0.55 ms, medians): the Frame Wait zone (in-flight fence, image acquire and image fence) is larger with the new engine. Waiting on the card would fit "the CPU records ahead of the GPU", but I did not check which of the three it is. If the owner wants a number for the
  frame time with the heat taken out, it needs a cooled laptop (or a fixed GPU clock, which I did not set) and many alternating runs; I did not go further.

**Check 9's default mode: the cloud's guess holds at 144 Hz, and the 8.3 ms at 60 Hz was not there for part of today.**
The owner agreed (in this session, 31 December) to the panel going to 144 Hz and back. I set 1920x1080 at 144 Hz dynamically through
the Windows display API (`ChangeDisplaySettingsEx` with no flags: not saved, so a restart would also have returned it to 60 Hz), ran the
runs, and switched back in a `finally`: the mode was read after each of the six 3000-frame runs (144 Hz) and once after the switch back (`1920x1080 @ 60 Hz`, controller `60 Hz`, 10:06:18); the two `--max-fps 144` runs and the later 60 Hz runs were not read back. Both engines,
`--frames 3000 --window 640x360 --max-fps 1000`, the mean frame time from the engine's frame-limit line:

| panel | `--present uncapped` | `--present vsync` | neither (Mailbox) |
|---|---|---|---|
| **144 Hz**, new engine | 1.010 ms | 6.939 ms | **3.470 ms** |
| **144 Hz**, old engine (`34b102b`) | 1.015 ms | 6.938 ms | **3.474 ms** |
| 60 Hz, new engine, 00:40 to 00:41 | 1.117 ms | 16.660 ms | 1.199 ms |
| 60 Hz, old engine, 00:39 to 00:40 | 1.005 ms | 16.634 ms | 1.079 ms |

- **At 144 Hz the default run is about 3.5 ms: "the guess holds"** in the section's words: 3.47 ms is half of the 6.944 ms refresh, two images to each
  refresh, with the Mailbox present mode (frame wait median 0.09 and 0.16 ms, worst 14 and 18 ms). The old engine does the same, so this does not come from the
  frames-in-flight change. Uncapped ran at the cap (1000 Hz, about 1.0 ms); vsync at one image per refresh (6.94 ms).
- **The 8.3 ms at 60 Hz** (yesterday: 8.316, 8.323, 8.305 ms with `--max-fps 144`) is about half of 16.667 ms (8.31 to 8.35 ms), the same relation. **But it was not
  there for the runs I made at 00:39 to 00:41 today, with the same executables**: `--max-fps 144`, default mode, gave 6.990, 6.944, 6.944 ms (old) and
  6.944 ms three times (new), that is the limiter's own 6.944 ms, and with `--max-fps 1000` the default mode ran at about 1.1 ms (table). After the 144 Hz round
  trip at 10:07, the same `--max-fps 144` runs gave **8.315 to 8.321 ms** again, three times each for old and new. So a frame time of half a refresh, which is what two images per refresh would give, was there at 60 Hz yesterday and at 10:07 and 11:11 today but not at 00:39 to 00:41; I did not find what differed between those times, only that the executables and arguments were the same (the three present-mode
  and swapchain lines were the same in all of these runs: Mailbox, 3 images). The numbers of both states are in `D:\sv\logs`
  (`r3-c9-*`, `r3-144hz-*`, `r3-60hz-after-*`, `r3-60hz-end-*`, `tip-check9-*`). I cannot say whether the difference is the engine or the machine; when the hold was absent the limiter reached its own rate (6.944 ms with `--max-fps 144`) and with `--max-fps 1000` the frames took 1.0 to 1.2 ms. At 11:12 the new engine with `--max-fps 1000` in the default mode gave 8.347 ms (3000 frames in 25.0 s).

**Files left in the checkout: PASS. None of the three files appeared.** Before pulling I took `git status --short --ignored` (8 entries: 3 build folders, `cache/`, `heightmap_out/`, `imgui.ini` and two of the three leftover files; the later snapshots have 7, 4 of them build folders) and deleted the three leftover files my last Debug `ctest` had made, so that a re-creation would show. After the new
Release `ctest`, after the new Debug `ctest`, and after the `-V` reruns, **`test_finite_prefab_tmp.prefab` and `test_persist_on_load_tmp.prefab.plain` in the
checkout root and `build\tests\test_sm_switch_dial_tmp.scene` did not exist** (looked for by name, because `--ignored` folds `build/` into one
line), and the `--ignored` list before and after each run was identical (`build-34b102b/`, `build-790f9abb/`, `build-validate-790f9abb/`, `build/`,
`cache/`, `heightmap_out/`, `imgui.ini`). `%TEMP%` (37 entries) and `%APPDATA%` (85 entries) were identical before and after each of the two full runs, by name; for the `-V` reruns I kept only `%TEMP%` (38 entries: `d.txt`, a scratch file of mine, had been added before them; identical before and after) and the `--ignored` list, and no `%APPDATA%` snapshot. The suites are `test_serialize` and `test_scenemanager`, which ran in both. (`%TEMP%` held 37 names against my 25-name baseline of 30 December; I did not look up what each of the 12 added ones is, but none starts
`supersonic`, `ss_` or `hp11_`, and they were the same before and after each run.)

**The full `ctest`, both configurations: 155 tests, 147 passed, 0 failed, 8 skipped.** Release 3 min 54 s, Debug 28 min 27 s. (ctest's own line
says "100% tests passed, 0 tests failed out of 155", which counts the 8 Skipped as passed; they are NOT CHECKED.) Before (`34b102b`): 145
passed, 2 failed, 8 skipped. **The two that failed, `test_audio` and `test_packedassets`, now pass**; nothing else changed state. The same 8 suites are
Skipped as before: `test_netsock`, `test_userdata`, `test_savegame`, `test_audiospatial`, `test_audiotransport`, `test_hotreload`,
`test_textshaping`, `test_orderindependence`, for the reasons recorded in the second run (read again this time for `test_hotreload`,
`test_audiospatial` and `test_audiotransport`: the same reasons, the machine opened a real audio device; the others I did not read with `-V`
again). `test_lookup` and `test_shaderlock` passed in both (no counts: no `-V` this time).

**One MP3 decoder: PASS on the engine side; the listening items are NOT CHECKED.**
- `ctest --test-dir build -C Release -R "test_audio|test_packedassets" --output-on-failure -V`: **`test_audio: 3179 checks, 0 failures`** (it was 55 of
  3101 failing), **`packedassets: 142 checks, 0 failures`** (it was 1 of 138). The pattern also matches `test_audiostreamkeeper` (87 checks),
  `test_audiowake` (90), `test_audiospatial` (353; Skipped for 2 cases, the real audio device) and `test_audiotransport` (1599; Skipped for 2
  cases, the same reason), all 0 failures. The lines asked for, kept:
  `note: stereo with a LAME header: Media Foundation 15600 frames, dr_mp3 13230, lag 1729, error 0.0001, correlation 1.00000`,
  `note: stereo without one: Media Foundation 14448 frames, dr_mp3 14976, lag -528, ...`,
  `note: mono, MPEG-2: Media Foundation 8112 frames, dr_mp3 6615, lag 1153, ...`,
  `note: stereo with ID3 tags: Media Foundation 15600 frames, dr_mp3 13230, lag 1729, ...` (all four identical to the first and second runs), and the one
  `test_audiotransport` prints: `Media Foundation (LoadMp3System) decodes the stereo MP3 fixture to 15600 frames; the engine to 13230`.
- `test_audio.exe --mp3-dir` on Penumbra's sound folder (16 MP3 files): **no `FAIL` line, 16 decoded, 0 failed** (the exit code was not saved), 280 s of audio in 370 ms. The
  tool now says it decoded with dr_mp3 (`AudioClip::Load`) "compared with Media Foundation", the other way round from the first run: 12 files with a finding (all of them
  `FINDING:length`), worst length difference 2291 frames = 51.95 ms (`thunder.mp3`, the same as before), worst normalised RMS error 0.0016, lowest correlation
  1.00000; 0 files that Media Foundation refuses. Magic Portals holds **no audio of its own on this PC**: none of the game's files, and no MP3 in its scratch clone (only the engine's 4 sample `.wav` files). The only MP3s on the PC are third-party sample files in the ignored `reference` folder of the first clone (`D:\sv\games`), which are not the game's, so `--mp3-dir` on the game's audio is NOT CHECKED, not passed.
- **Penumbra, check 3 with `engine\` at `d85c22722`** (a scratch clone of its `main` `d4725eaf`, unchanged since yesterday; I fetched it at the start and again before
  the run; nothing committed): build exit 0 in 6 min 3 s (the same 15 lines `D9025 : overriding '/W4' with '/W0'` as in the earlier runs, a command-line note and not a warning about code), and `test_pn_all`: **17
  suites, 17 passed, 0 failed, 0 skipped, 0 not run, 35.4 s.** `test_pn_audio`: **321 checks, 0 failures**, the same as at the pin and at `34b102b`. The lengths it prints
  are now dr_mp3's: each MP3 is shorter or longer by 0.01 to 0.05 s than in the run at `34b102b` (12 shorter, 4 longer; the `.ogg` files did not change) (largest: `thunder.mp3` 6.31 s to 6.26 s, `help.mp3` 4.98 to 4.93, `sword01.mp3` 0.38 to 0.33,
  `newgame.mp3` 3.59 to 3.54), inside the test's 0.1 s.
- **You (the listening items): NOT CHECKED.** I cannot hear. Penumbra built with `engine\` at `d85c22722` is at `D:\sv\games2\penumbra\build`; I kept that one scratch clone for this (the Magic Portals and HUSK clones are next to it in `D:\sv\games2`, not deleted). Magic Portals has no audio here.

**The other two games at the same engine commit** (scratch clones of their `main`, nothing committed; the mains were `8db9282d` and `812d4ece`, unchanged since
the start of the round; `engine\` moved from `34b102b` to `d85c22722`, built with `-j 3`; the runs at each game's own pin were not repeated, since neither the pins nor the games' mains
changed):
- **Magic Portals**: build exit 0 in 10 min 1 s (15 `D9025` lines, as before); `test_mp`: **103 suites, 57 passed, 46 skipped, 0 failed**, the same as at `34b102b`. The 46 skipped
  are the ones that need converted levels, `chapters.json` and `reference\extracted`, which this PC does not have, so they are NOT CHECKED. `test_mp_timebase` 319 checks, `test_mp_framerate` 206 checks, 0 failures
  each. **`test_mp.exe` again left 120 folders named `supersonic-test-mp-*` in `%TEMP%` (created while `test_mp.exe` ran, 11:04:17 to 11:04:36), the finding of the second run; it is unfixed in Magic Portals.**
  I deleted them (names in `r3-temp-left-by-mp-suite.txt`), and the only other difference in `%TEMP%` from before the game runs was two scratch files of mine, `husk-last.txt` and `husk-now.txt`, which I deleted too.
- **HUSK**: build exit 0 in 5 min 14 s with the one `C4127` warning at `supersonic/game/HuskScreens.cpp(490)` as before; `ctest`: **11 of 11 passed** in 55 s. The check counts are identical to
  the run at `34b102b`: crowd 32, escape 875, foundation 84, fx 1018, layer 10754, rules 395, scenarios 154, shell 1922, all 0 failures, and the three audio level lines of
  `test_husk_shell` are identical too. Still NOT CHECKED: `testTheEnginePlaysIt` of `test_husk_shell` (it needs `HUSK_AUDIO_DEVICE` and the log does not say it was skipped).

### Things for the owner, after this run

1. **Yours: the listening items.** Penumbra with `engine\` at `d85c22722` is built at `D:\sv\games2\penumbra\build` (kept for this; it can be deleted, or built again in about 6 minutes).
   Nothing here tells me how the changed MP3s sound: their length differs by 0.01 to 0.05 s from the run at `34b102b`, and against Media Foundation the lag is 528 to 577 frames (12 to 13 ms).
2. **Two frames in flight: nothing wrong found, and no gain shown.** Check 4, the sync-validation control, the sync runs on `MainScene` and the 20 pictures found nothing wrong on this card in these runs. A drop in frame
   time is not shown: the section's command was CPU-bound in the first set (frame wait 0.006 ms), and in my heavier picture the two engines are inside the laptop's own heat drift (74 to 87 degrees C, clock 1042 to 1950 MHz, read before the runs of the second set). What differs
   in the same direction in every pair is the frame wait in the GPU-bound picture (larger with the new engine) and the `[Gpu]` total at 1080p (higher with the new engine, 9 of 9 pairs). If the cloud wants a
   frame-time figure, it needs a cooled laptop and many alternating runs, or an engine option that fixes the GPU clock; I did neither.
3. **Check 9: the guess holds at 144 Hz; at 60 Hz the 8.3 ms was absent in the runs I made at 00:39 to 00:41.** At 144 Hz the default mode runs at 3.47 ms (two images per refresh) with both engines; at 60 Hz it
   runs at 8.3 ms (again two per refresh) except in those runs, when the same executables ran at the limiter's own rate (6.94 ms with `--max-fps 144`, about 1.1 ms with `--max-fps 1000`). It was present
   at 10:07, 11:11 and yesterday; I made no measurement in between. I do not know what held it back at 00:39 to 00:41; both engines agree to within 0.01 ms in the 144 Hz and the 8.3 ms states (in the 00:40 set the new engine, which ran second, was about 0.1 ms slower on two rows). The panel read 60 Hz at 10:06:18 and in the runs after it (the saved mode was not touched).
4. **Memory.** On this 16 GB laptop the Debug build (started with 6 jobs, as in the earlier rounds) was stopped by Claude Code for low memory; the rest of it ran to the end with `--parallel 3` (a full Debug build at 3 jobs was not tried). The cloud's build instructions for the laptop
   could say so.
5. **Still NOT CHECKED, because nothing here could:** the exported game under `C:\Program Files` (the `icacls` folder stands in); the read-only-attribute case of `test_hotreload`; the other Skipped
   cases of the 8 Skipped suites (the reasons are recorded in the second run); Magic Portals' 46 skipped suites and its MP3 files (none on this PC);
   HUSK's `testTheEnginePlaysIt`; every listening item; a frame time with the laptop's heat taken out.
6. **What I changed outside the repository on this run:** the panel's current mode (144 Hz and back, not saved), my own ignored files and the 120 Magic Portals temp folders deleted as above, `D:\sv\` scratch folders (the clones of Magic Portals, HUSK and Penumbra are still in `D:\sv\games2`; so are the logs and the other folders). Nothing was installed. Nothing was committed in any game. Reports so far, this one included, are on
   `local-verification-windows`; I pushed nothing to `claude/beautiful-cray-qs85oy` or `main`.

### Not finished when this was pushed (31 December 2026, 11:40)

The owner had to stop at short notice. What is missing, so that someone can carry on from another computer:
- **Review:** three independent reviewers checked this section against the raw logs after the first push of it; their findings are applied in the commit that carries this text (wrong counts, overclaims about heat and about causes, the Magic Portals audio sentence, the deleted-clones sentences). They found no wrong pass/fail verdict. Nobody has checked it a second time.
- **The raw logs are on the laptop only**, in `D:\sv\logs` (files `r3-*`), with the scripts `D:\sv\r3-*.ps1` and `D:\sv\scripts`; nothing of them is in the repository. The numbers in the tables above are copied from them.
- **Not done at all:** the listening items (Penumbra with the engine at `d85c22722`, built at `D:\sv\games2\penumbra\build`); a frame time with the laptop's heat taken out; everything listed as NOT CHECKED above.
- **Clean-up not done:** the scratch clones in `D:\sv\games2` (Magic Portals, HUSK and Penumbra) are still there, although the owner allowed deleting them; so are the old build folders in `D:\sv\Supersonic-Engine` (`build-34b102b`, `build-790f9abb`, `build-validate-790f9abb`) and the copy `D:\sv\engine-34b102b`.
- The cloud branch `claude/beautiful-cray-qs85oy` was still `d85c22722` when I last looked (11:12); everything here was run on that commit.
