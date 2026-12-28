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
Pass: the same results and check counts both times; for HUSK too, with its own tests. Magic Portals has 0 failures and
needs the converted levels on the PC. Penumbra's `test_pn_render_hud` was already failing there.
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
Select-String -Path ..\sound.log -Pattern "ran dry"
build\Release\SupersonicEngine.exe --frames 600 --scene assets/scenes/MainScene.scene --audio-stats
build\tests\Release\audio_listen_host.exe stream "<a long .mp3 from a game>"
build\tests\Release\test_audio.exe --mp3-dir "<Penumbra's sound folder>" > ..\mp3-penumbra.txt
build\tests\Release\test_audio.exe --mp3-dir "<Magic Portals' sound folder>" > ..\mp3-mp.txt
```
Pass: no `ran dry` line, `backend xaudio2`, `underruns 0`.
You: no clicks or stuck sounds; Pause and Stop work; left and right are right. Unplug the headphones while it plays (never
tried). Centred sounds may be 3 dB quieter than with the old output: is that fine?
MP3: a loose file and a packed or streamed one use different decoders on Windows. Expect about 12 ms difference per Magic
Portals file. Over 100 ms in Penumbra would break its audio test. You: keep this, or use one decoder.

- [ ] **9. Window, mouse and screen.** Agent, then You. Rows 9.23, 9.24, 10.06, 10.53, W4.161 to W4.165, BK.HS21.02.
```powershell
build\Release\SupersonicEngine.exe --frames 601 --window 640x360 --max-fps 60
build\Release\SupersonicEngine.exe --frames 601 --window 640x360 --max-fps 144
build\Release\SupersonicEngine.exe --scene assets/scenes/MainScene.scene --cursor-mode confined
```
Pass: the `Frame limit` line shows a mean frame of 16.66 to 17.17 ms at 60, and 6.94 to 7.29 ms at 144. In the third run,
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
  exported game must run its scripts. From the code, they would not load if it is installed under Program Files.
- [ ] **14. Other languages.** You. Row BK.HU4.02. Set Windows to that language; the game shows it.
- [ ] **15. Loading the next level ahead of time.** Agent. Row W4.208: run its command with one of the game's `.mp3`
  files. Pass: exit 0 and no `[AudioClip]` error line.

## Known failures

The one recent Visual Studio run was in CI (27 December, Debug only, an older commit). 8 test programs failed.

- `test_audio` and `test_packedassets` still fail on the MP3 difference (55 and 1 checks in CI). Another count is new.
- The other six (`test_ai`, `test_camerarig3d`, `test_hotreload`, `test_orderindependence`, `test_tilecollision`,
  `test_userdata`) were changed since and not re-run with Visual Studio. A failure there is worth reporting.
- `test_savegame`, `test_userdata`, `test_hotreload`, `test_orderindependence` and `test_textshaping` end Skipped, and
  `test_netsock` did in CI. Without Developer Mode, so do `test_packaging`, `test_exportpreset` and `test_assetio`. Others
  may, and say why.
- `test_userdata` may now and then fail one write with "Permission denied". Run it a few times and report the count.
- `test_ai` is slow in Debug and has never finished under Visual Studio. A wrong recorded value in it is a real finding.

## Not needed before shipping

The two waiting shader batches (the Linux PC can do them). Android, iOS and macOS. Speed benchmarks. The look and feel
of the editor. The rest of the testing queue is still worth doing later.
