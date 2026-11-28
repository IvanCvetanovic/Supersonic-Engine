# Local verification handoff: the fixture suite (F13), 28 November 2026

**Read this first if you are the agent asked to verify F13 on the owner's laptops.**
It says what F13 is, what the cloud session has and has not checked, and what to run, in order, with the
result each step should give *written down before it runs*. It is the fourth document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) and
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md), and it points back to them for what they already
say (the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute screenshot paths) instead
of repeating it. Read the Rules of the E0 handoff once.

The work is the "Laptops", "One laptop" and "Eyes" legs of the verification of card
[F13](2026-11-27-plan/cards/F13.md) in the [detailed plan](2026-11-27-detailed-plan.md), and the tracker row for F13
stays "in review" until this document's Outcome is in. The branch is `lane/b`, which carries F8 (the validation
tree, the loaded-layers check and `test_gpupass`, which F13 builds on) and X2 beneath it. The code to verify is
**`9c144d2`** (the F13 commits are `2d31f9b` the scenes and the CPU suite, `31edecc` the tool and the `fixtures`
step, `32698a8` the measured wall time and the baseline's format, `ab1f42e` a failing check keeping its exit code
through `xvfb-run`, `c78195c` the first baseline and this file, and **`9c144d2` the review fixes, which changed what a
capture is: the engine is now run as a packaged game, not as the editor, so the pictures, the md5s and the sizes below are
not the ones `c78195c` recorded**; the commit after `9c144d2` adds the new baseline and changes documents and comments only). Wherever this
document says `9c144d2` it means that code. Nothing has been pushed to `main`, no tag exists, no game has moved its pin.

Like the other records in this directory it is a dated snapshot: do not edit the sections above
[Outcome](#outcome) to match what you find. Append to Outcome, on a new branch, `local-verification-f13`, and not
to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, delete an assertion, mark something
   Skipped or edit a catalogue entry, a scene or a recorded md5 to get green. **A moved md5 is never a number to
   re-record to make a check pass**: `python tools/fixtures.py diff` says where the picture moved, and what moved it
   is the finding.
2. **The expectation for every step is written down before it runs.** A result that differs from it is reported,
   not explained away.
3. **Baselines are per machine.** Each laptop records its own (its file name carries the GPU and driver that drew
   it) and the cloud's file, for llvmpipe, is for llvmpipe: a laptop's `check` against it is *not checked*, by
   design, and that is not a failure. Commit the files you record on `local-verification-f13` only; whether they
   join `main` is the owner's.
4. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`. Do not push to
   `main`, do not tag, do not bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`. F13 touches
   nothing a game builds, ships or draws, so **no game's suite is asked for here.**
5. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the
   machine: report it as that, with the exit code. The tool runs the engine about sixty times per `selftest`: if
   Smart App Control stops it after the first, say so and stop; do not turn the feature off.
6. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop, and add the Python version and which of
   `python` and `python3` answers (`tools/fixtures.py` is Python 3.8 or newer, standard library only).
7. **Use absolute paths** for `--png-dir` and for anything else written to disk, and run from the repository root:
   the tool launches the engine there, because asset and shader paths resolve against the working directory.

## What F13 is

`AllPasses` and `MainScene` have one casting sun, two casting point lights, no environment, no spot, no probe, no
cut-out and no 2D light, so a picture gate over them says nothing about the shader paths the next edits touch. F13
adds the gate for the rest, and the tool that makes it a gate rather than a pile of pictures.

- `tests/fixtures/`: nine scenes and `fixtures.json`, the catalogue (name, scene, frames, window, flags, covers, how
  to see the feature change the picture, what each picture should show; the nine at 640x360, the two references at 1280x720). `ibl_flat` (a constant warm HDR),
  `probe_box` (a probe with two spheres inside it and two outside), `spot_shadow`, `sun_noshadow` (the roadmap's
  probable-defect case: ONE directional that does not cast, plus a casting spot), `cutout` (alpha holes that also cut
  the shadow), `skinned_caster` (two clips), `light2d_sprite`, `light2d_standup_gloss`, `sprites_displayencoded` (the
  shape both live games render: DisplayEncoded, Alpha, Additive and Premultiplied quads, Rgb565). Two assets: a flat
  8x4 Radiance file and a texture with transparent holes. The roadmap's tenth, 2D shadows, is not here: Light2D
  shadow strips are runtime-only and cannot be written in a scene file, so `test_gpupass` covers them.
- `tests/test_fixturescenes.cpp`: the CPU suite (276 checks with one baseline file committed: 228 and 48 for each baseline
  file it reads, so a laptop's committed baseline adds 48). Each scene loads and holds what its tags claim, and *loses the
  claim* when the feature is taken out of a fresh load of it; AllPasses and MainScene satisfy none of the tags that mark the
  gap; at least one baseline is committed and the committed baselines name exactly the catalogue's entries.
- `tools/fixtures.py`: `list`, `record`, `check`, `diff`, `selftest`. **It runs the engine as a packaged game**: it copies
  the binary (and the `.so`/`.dll`/`.dylib` files beside it, the script plugin among them) into a temporary folder with a
  `game.manifest` and runs the copy from the repository root, so a capture is the scene at exactly the window's size, needs
  no `imgui.ini` and never reads or writes one, and every run must say `[GameRuntime] Running as a packaged game` or the
  tool refuses it. A baseline is an md5 per fixture keyed by the
  SELECTED GPU's name and the Vulkan version and driver number it reports (the engine's own log lines). `check`
  renders every entry twice (byte-identical PNGs, equal `[Counts]`), then compares with the file for this device;
  none is `NOT CHECKED`, exit 77, never a pass. `--require-validation` fails any run without `[Engine] Clean exit
  with validation active.`. `diff` renders with two builds, or compares two folders of `--png-dir` output. `selftest`
  is the tool's own control (see below).
- `tools/check.sh fixtures`: the validation tree, the selftest, then `check --require-validation`. Bash, Linux and
  macOS; see F7 of the F8 handoff for why it is not asked of the Windows laptops.
- No engine symbol, option, file format or picture changes, no `UPGRADING.md` entry (the fixtures are not under
  `assets/`, so a packaged game does not carry them), and **no `.spv` changed** (`git status -- assets/shaders` was
  empty after every build).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 (Vulkan 1.4.318, LLVM 20.1.2)
under Xvfb, validation layer 1.3.275, Python 3.13, with 2 jobs on a shared 4-CPU box (the numbers below are from
`9c144d2`; the first pass's values, from the editor-viewport capture, are in the bullet before "Not checked here"):

- **Build:** every target, `-Wall -Wextra -Werror`: no warning. **All 70 ctest entries pass** (69 suites and
  `test_reporttext`) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`; `test_fixturescenes` is 276 checks, 0
  failures. `tools/check.sh docs` passes (69 suites).
- **Recorded on lavapipe**, in the validation tree with the clean-exit line in every run, each picture twice, byte for
  byte equal, **as a packaged game** (the picture is the window's size: 640x360 for the nine fixtures, 1280x720 for the two
  references):

  | Entry | frames | picture | md5 |
  |---|---|---|---|
  | AllPasses | 40 | 1280x720 | `d1901bbfb8e0bec86cab25e3a08a25f8` |
  | MainScene | 120 | 1280x720 | `5ed6f14682fe3dcaf9e9779ee3467aca` |
  | ibl_flat | 12 | 640x360 | `5608c935af9b885ad6e4c44fd5f3ba6a` |
  | probe_box | 12 | 640x360 | `3ef41e3b1106e5fa9d3ccf339f6e3621` |
  | spot_shadow | 12 | 640x360 | `056d9c23102f0d2fad376e03ff4c93a9` |
  | sun_noshadow | 12 | 640x360 | `ec4050fe8439872e02bb266d6f927109` |
  | cutout | 12 | 640x360 | `8b3def3bf5fa03b0c734ee4d805cfa67` |
  | skinned_caster | 12 | 640x360 | `221485047d931313c5746dd5ce646fcc` |
  | light2d_sprite | 12 | 640x360 | `78fd829edc611beb145b605cf3cdad86` |
  | light2d_standup_gloss | 12 | 640x360 | `04eec43216891900e13fd590c3918648` |
  | sprites_displayencoded | 12 | 640x360 | `a2b47dd9a464959d1b53c5dd98b8285b` |

  Recorded once at `9c144d2` (a clean tree: the baseline's `engineCommit` is `9c144d2634fb`). **The AUTO Release tree
  (layers off) then `check`ed against it: the same md5 and the same PNG bytes for all eleven**, which is the evidence for
  keying baselines by device alone and not by whether the layers were on. (It gave the same for the first pass's
  editor-viewport pictures.)
- **Is the old gate still the gate?** The 11 November handoff recorded AllPasses `11a10ad1...` and MainScene
  `5d846b4e...` against the engine at `4261485`, in the editor's viewport capture (755x389). Measured at `ab1f42e`, in
  that same capture: **AllPasses unchanged** (`11a10ad1...`) after 76 commits (`git rev-list --count 4261485..b018a46`;
  the first pass wrote 44, the card's figure, which no range of this tree gives) including the physics rewrite, and
  **MainScene moved** to `f640f118...`. Not bisected: AllPasses's two rigid bodies are still falling at frame 40 and
  MainScene's two have come to rest by frame 120, so the moved picture is consistent with the friction, restitution and
  sleeping changes and with nothing in the renderer, which AllPasses would show. That is an inference, not a measurement.
  **Since `9c144d2` the two references are captured as a game, so their md5s (above) are not comparable with the
  11 November values and nothing here says whether those pictures moved again**: the answer above is for the editor
  capture, at `ab1f42e`, and stands as history.
- **`tools/fixtures.py selftest`**: 75 checks with `--require-validation` on Linux (39 of them need no engine), 0 failed.
  `tools/check.sh fixtures` end to end with the layers on: 4 minutes 28 seconds on a shared box (load average 5.7, two jobs, the trees already built): the 75-check selftest, then `check --require-validation` over eleven pictures twice each, where MainScene's 1280x720, 120-frame picture is about 31 seconds a run. It shows a byte flipped in a copy of a rendered
  picture is exactly one differing pixel at the place; the same pixels in a differently filtered file are identical; a
  different window (1180x700) differs; a picture is the window's size; **a skewed `imgui.ini` moves the EDITOR's picture (the
  control) and does not move the capture**; **every fixture's flip changes its picture** (the covered feature taken out,
  e.g. `ibl_flat` with no environment: 230,400 of 230,400 pixels; `probe_box` with no probe: 15,857, inside
  (86,115)-(287,212); `spot_shadow` with the spot not casting: 3,380; `sun_noshadow` with the sun casting: 6,070; `cutout`
  with no cutoff: 11,419; `skinned_caster` with no animators: 43,539; `light2d_sprite` with the lamp off: 175,432;
  `light2d_standup_gloss` upright off: 28,549 and gloss off: 21,734; `sprites_displayencoded` as LinearHdr: 230,400, with no
  Rgb565: 230,251, with the additive quad as Alpha: 24,336); no baseline exits 77; an altered md5 fails and its verdict line
  names the fixture, also when the run is relaunched under an xvfb-run that exits 5 (it does, on its own, when its cleanup
  races the X server: it twice replaced a failing check's 1); a log without the clean-exit line fails
  `--require-validation`; a log without the game line is refused; `record --only` into a baseline from another commit is
  refused and leaves it as it was; `diff` of an engine against itself is identical, of two different engines (a wrapper that
  adds `--compact-scene`) is not, in either order, and `--arg`, `--base-arg` and `--new-arg` each reach their runs.
- **Failing first, and mutation-checked.** First pass: the suite failed with the catalogue absent (1 check, 1 failure); the
  selftest's first full run failed 1 of 41, the gloss flip of `light2d_standup_gloss` rendering an identical picture
  (the default Light2DEye is the lamp mirrored across y = 0, which sits behind sprites that face the lamp from below), so
  the fixture was re-laid. Mutations each fail exactly the case that guards them: for the suite, a spot edited to not
  cast, the `.hdr` moved away, an opaque cut-out texture, a `RigidBody` in a fixture, a catalogue edit without
  re-recording, a damaged baseline md5; for the tool, the Paeth predictor, the repeatability check, the validation
  requirement, the size comparison, the inside/outside count, the signature source, a `check` that never reports a moved
  md5, a `check` with no baseline that passes, a relaunch that returns xvfb-run's status. **Review pass (`9c144d2`):**
  before the change the two folder-diff cases failed (the summary said "2 differ" and had no "not compared"), the merge
  case failed (exit 0, file REWRITTEN) and the suite passed with the baselines absent (226 checks, 0 failures); each is
  now red when its mutant is applied: a verdict printed without the fixture's name, a diff whose second side is the first,
  a diff that drops `--arg`, a `record --only` with no merge guard, an engine copy with no manifest (the tool stops:
  "did not start as a game"), either Paeth tie broken the other way, the inside and outside counts swapped, the channel
  maximum taken as a sum, alpha ignored.
- **What moved, old to new.** The first pass's md5s (the editor's 755x389 viewport, recorded at `31edecc`, `32698a8` and `ab1f42e`
  and committed in `c78195c`) are replaced because the capture changed, not because a check failed: AllPasses
  `11a10ad1b6c68960ac75198c72a1fd71` to `d1901bbfb8e0bec86cab25e3a08a25f8`, MainScene `f640f118318094bd8cd70f81d1b8efa2` to
  `5ed6f14682fe3dcaf9e9779ee3467aca`, ibl_flat `e2147249478c40ee77f76b2aa78152ab` to `5608c935af9b885ad6e4c44fd5f3ba6a`,
  probe_box `7d33831ecaf1eef205c7624a052a7ac4` to `3ef41e3b1106e5fa9d3ccf339f6e3621`, spot_shadow
  `e386f627214b146dd8694aa1620c588b` to `056d9c23102f0d2fad376e03ff4c93a9`, sun_noshadow `2650322164b3bbdda0d4e140a1da333c` to
  `ec4050fe8439872e02bb266d6f927109`, cutout `7e61b5ca302512cbdd03bf1372c8e3c5` to `8b3def3bf5fa03b0c734ee4d805cfa67`,
  skinned_caster `6bf2c006d5cf16f03ffa7d309f293edb` to `221485047d931313c5746dd5ce646fcc`, light2d_sprite
  `0ffb26b5d6e025a02a9daf0eef9f6217` to `78fd829edc611beb145b605cf3cdad86`, light2d_standup_gloss
  `229fdd82c3098c152d3cea108c656034` to `04eec43216891900e13fd590c3918648`, sprites_displayencoded
  `a0ae3fbcf5d5bddb57ad9b6c4b464609` to `a2b47dd9a464959d1b53c5dd98b8285b`. Every one moves for the same reason (a game's
  picture is a different picture at a different size, and six scenes lost their decoy), so none says the renderer moved.
- **ASan, UBSan and LSan:** `test_fixturescenes` in the sanitizer tree (`RelWithDebInfo`), 276 checks, no report, through ctest and by hand. The other suites were not rebuilt there: nothing else changed.

**Not checked here, and so your list:** anything under MSVC (`/W4 /WX` has never seen the suite), any real GPU (the
baselines are lavapipe pixels, a same-machine oracle), the tool under Windows Python (including the engine copy: the tool
runs a COPY of `SupersonicEngine.exe` and the DLLs beside it from a temporary folder, which Smart App Control has not
seen), the validation layers' version on the laptops, and the **eyes** check, which no agent can do (I looked at all eleven
`9c144d2` pictures and at the first pass's editor ones, and the first pass's were wrong in the ways below; that is a look,
not the acceptance).

## A finding the fixtures made, and what review found about it

**First pass (`c78195c`): "one lit drawable per static scene is drawn cream, whatever its material, from the second or
third frame on."** Found while lighting the fixtures: a floor and a cube and a sphere under a spot rendered the floor a
uniform pale yellow (230, 215, 164) however its albedo or the lights were changed, while the cube and sphere looked
translucent. It was one drawable, the third from last created, absent in frame 1; it was in the reference scenes too (the
`Bender (Skinned)` slab of `AllPasses`, orange in a game and cream there). The first pass called it an engine question,
worked round it with a `Decoy` cube in every lit scene, and left "a game's picture" as not examined.

**Review of `b018a46..c78195c` answered the question it left open: it is a property of the editor-viewport
capture, not of the lit scene.** Captured as a packaged game, the same `spot_shadow` scene on lavapipe has opaque objects
and every caster's shadow (a sphere with its shadow ring, a cube and a pillar with theirs), no cream drawable and nothing
translucent, at frame 1 and at frame 12 alike; the editor capture of it showed the pillar translucent with the editor's
grid through it, the sphere with no shadow at all, and one cream cube. In the editor the artefact starts when the
viewport target first resizes (frame 1 is the 1280x720 window-sized target; frame 2 is the 1260x607 panel and frame 3 on
the 755x389 one). So the first pass's baselines gated a picture with the editor's own drawing in it, which also made the
`spot_shadow` flip move only 1,135 pixels (3,380 as a game), and the fixtures' `shows` text promised shadows that were
not there. Since `9c144d2` the tool captures as a game, the six `Decoy` cubes are gone from the scenes, and the whole
class of finding about the editor's capture is out of the baselines. (`probe_box`'s decoy had also been drawn over the
outside metal sphere, because the camera looks along it; it is gone with the rest.)

**What this does not settle, and is not F13's:** *why* the editor's viewport does it (one drawable's per-instance
record read wrongly after the first resize is a hypothesis, nothing was read from the GPU); whether it happens in the
editor on a real GPU; and whether a game that resizes its window shows it (a hidden capture never resizes, so none of
the above says). Those are the owner's to take on or leave; the fixtures no longer depend on the answer.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| MSVC `/W4 /WX` build of `test_fixturescenes`, Debug and Release | zero warnings | GCC `-Wall -Wextra -Werror` is clean; MSVC has not seen it |
| `ctest -R test_fixturescenes` on the laptop | exit 0, `276 checks, 0 failures` with the cloud's one baseline file in the checkout (**48 more for each baseline file that is committed**) | CPU only, no device; it reads the repository root |
| `python tools/fixtures.py list` | eleven entries, the two references then the nine fixtures, each with a `shows:` line | |
| `python tools/fixtures.py selftest --require-validation --exe <engine>` | `75 checks, 0 failed` on Linux; 74 on macOS (the xvfb-run control is Linux only); 67 on Windows (also no wrapper-script controls, the `diff` ones with two different engines, or the `imgui.ini` ones, all POSIX only: it prints `skip` for the last) | the picture is the window's size, so nothing in it depends on a layout |
| `record --require-validation` with a Debug exe and the layers installed | writes `tests/fixtures/baseline/<device>.json` with `"validation": true`; the nine fixtures `640x360`, the two references `1280x720`, whatever the display scaling | the Debug tree turns the layers on by itself; a game's picture is the window's size |
| `check --require-validation` straight after | exit 0, `11 picture(s) match the baseline` | two runs on one machine are byte-identical |
| The same `check` with a Release exe built without the layers | exit 0 without `--require-validation` and **identical md5s**; with `--require-validation` it exits 1 saying `validation layers were not loaded` | pictures are the same with the layers on and off; the requirement is the gate |
| `diff --base-dir <a> --new-dir <b>` on the same folder twice | `11 of 11 fixtures identical` | the comparison is of pixels |
| `diff --base <exe> --new <exe>` with one engine on both sides | `11 of 11 fixtures identical`, exit 0 | a build against itself: the shape of the standing use (L7) |
| `python tools/fixtures.py list` after L2 | unchanged | it reads the catalogue only |
| Cross-GPU `diff --report-only` of the two laptops' folders | **no number is expected**: the first measured answer to how far an AMD integrated GPU and an RTX 3060 differ | read it as a finding per fixture, never as a pass or a failure |

## The checklist

Absolute paths for anything written to disk. PowerShell shown; the E0 handoff has the fallbacks when a generator,
`pwsh` or `bash` differs on the PC. `python` is shown; use `python3` where that is the one that answers.

### L0: the machines

Record each laptop as in Rule 6. Run L1 on one laptop and L2 to L6 on **both**.

### L1: build and run the CPU suite with MSVC (one laptop)

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Release --parallel
cmake --build build --config Debug --parallel
ctest --test-dir build -C Release -R test_fixturescenes --output-on-failure
ctest --test-dir build -C Debug -R test_fixturescenes --output-on-failure
```

**Expect:** zero warnings; `276 checks, 0 failures` in both configurations (with only the cloud's baseline committed; each further committed baseline adds 48). A warning in `tests/test_fixturescenes.cpp`
is fixed in that file only and reported. A failure naming `tests/fixtures/` as missing means ctest ran from the wrong
directory (the suite's working directory is the repository root; a Visual Studio generator may need
`WORKING_DIRECTORY` honoured: report it). The `AssetDatabase` lines the suite prints (four: two distinct ones, `9 reference(s)...` and `10
reference(s)...`, each printed twice because the references load in two checks) are references that carry an identity no
asset answers to, the scenes loading without the asset scan, and are not a finding.

### L2: record, on each laptop

```powershell
New-Item -ItemType Directory -Force C:\fx\<machine>-1 | Out-Null
python tools/fixtures.py record --require-validation --exe C:\path\to\build\Debug\SupersonicEngine.exe --png-dir C:\fx\<machine>-1
```

**Expect:** eleven `recorded ... byte for byte equal` lines, then `wrote tests/fixtures/baseline/<device>.json`, naming the
GPU the engine selected and `validation active in every run`. **Read the `device:` line and record which GPU it is**:
on a laptop with two GPUs the key is the one the engine selects, not the one that is plugged in. If the engine fails
`--require-validation`, the layers are not installed or the exe is not a Debug build: say which. A record that says
two runs of one fixture wrote different pictures is the **most important thing this step can find**: the renderer is not
repeatable on that GPU. Report the fixture and both md5s and stop.

The sizes the lines print must be the windows' (`640x360`, `1280x720`): the tool runs the engine as a packaged game, so a
picture is the window's size and neither the display scaling nor an `imgui.ini` moves it. If a size differs, or the tool
stops saying `did not start as a game`, report it (the engine copy's `game.manifest` was not read) and stop. The tool runs a
**copy** of the `.exe` and the DLLs beside it from a temporary folder: if Smart App Control or a policy refuses that copy,
say so with the exit code, and do not turn the feature off.

### L3: check, and the validation requirement

```powershell
python tools/fixtures.py check --require-validation --exe C:\path\to\build\Debug\SupersonicEngine.exe
python tools/fixtures.py check --exe C:\path\to\build\Release\SupersonicEngine.exe
python tools/fixtures.py check --require-validation --exe C:\path\to\build\Release\SupersonicEngine.exe; "exit=$LASTEXITCODE"
```

**Expect:** the first exits 0 with `11 picture(s) match the baseline` and `the validation layers were active in every
run`. The second (Release, layers off) exits 0 with the **same md5s**: if a Release picture differs from the Debug one
on the same GPU, that is a finding (the layers or the optimiser changed what is drawn) and the cloud saw none. The
third exits 1 with `did not print "[Engine] Clean exit with validation active."` for a Release tree built without
`SUPERSONIC_ENABLE_VALIDATION=ON`: that is the gate working. Smart App Control: run each exe once (Rule 5).

### L4: the tool's own control

```powershell
python tools/fixtures.py selftest --require-validation --exe C:\path\to\build\Debug\SupersonicEngine.exe
```

**Expect:** `67 checks, 0 failed` on Windows (74 on macOS, 75 on Linux). It takes a few minutes: it renders every fixture and
every flip. A flip that renders an *identical* picture on a real GPU is a finding about that fixture on that GPU (its
feature changes nothing there): report the fixture and the flip and do not edit the scene.

### L5: the eyes, once on the cloud's pictures and once on a laptop

Open each PNG of `C:\fx\<machine>-1` and, for each, say whether it shows what `python tools/fixtures.py list` says it
shows. **An md5 of a wrong picture is a vacuous gate, so this look is part of the acceptance, and an agent never marks
an eyes item verified: a person does.** The cloud's pictures are not committed; ask the owner for
`png-validation` from the cloud session, or render your own and compare by eye. What to look for, in short: a warm
orange sky and spheres lit by it (`ibl_flat`); the left pair of spheres warm and the right pair dark (`probe_box`); a
cone of light on a dark floor with shadows falling away from it (`spot_shadow`); a blue spot cone and no sun shadows
(`sun_noshadow`); round holes in the quads and holes of light in their shadows (`cutout`); one bent and one twisted
model (`skinned_caster`); a pool of light on normal-mapped tiles (`light2d_sprite`); two upright sprites lit from below
with a pale highlight (`light2d_standup_gloss`); overlapping Alpha, Additive and Premultiplied quads on a flat blue
background (`sprites_displayencoded`). **There is no decoy cube any more, and no object should be cream or translucent**
(the `spot_shadow` sphere has a shadow ring, the pillar and cube have theirs; no grid shows through anything): a person
finding one is looking at a finding about the engine or the GPU, not the capture path. **The question the first pass left
open, for the laptop's GPU:** is the editor's viewport capture wrong there as well? Run the editor capture of
`spot_shadow` once and look at it beside the game picture (the editor path is the engine run with no `game.manifest` beside
it, from the repository root, which the tool no longer does):

```powershell
C:\path\to\build\Release\SupersonicEngine.exe --hidden --fixed-step --frames 12 --window 1280x720 --scene tests/fixtures/spot_shadow.scene --screenshot C:\fx\editor-view.png
```

**Expect nothing in particular: that is the question.** On lavapipe that picture is 755x389 with a cream cube, a translucent
pillar and the grid through everything, and the game picture is none of those. Report which of them the laptop shows. (It
rewrites `imgui.ini` in the repository root: it is gitignored, move yours aside first if you want it back.)

### L6: the cross-GPU diff (needs both laptops' folders)

Copy one laptop's `C:\fx\<machine>-1` to the other, then on either:

```powershell
python tools/fixtures.py diff --base-dir C:\fx\<amd>-1 --new-dir C:\fx\<nvidia>-1 --report-only
```

**Expect:** no particular number; this is the first measured answer, per feature, to how different the pictures of an
integrated Radeon 780M and an RTX 3060 are (owner-decisions section 7 asked for it with MainScene alone). Report each line
verbatim: the differing pixels, the bounding box and the largest channel delta, for `ibl_flat`, `probe_box`,
`spot_shadow`, `sun_noshadow`, `cutout`, `light2d_sprite`, `light2d_standup_gloss`, `sprites_displayencoded` and the two
references. If the pictures are different sizes the line says so and that is the result for that machine pair. Pictures
are never assumed equal across the two GPUs; each machine's baseline is compared with that machine's own earlier run.

### L7: the standing use, for the first picture-neutral change (S22a), not now

Every later shader change records, in its commit message, the output of

```powershell
python tools/fixtures.py diff --base <old SupersonicEngine.exe> --new <new SupersonicEngine.exe>
```

on each laptop. **Expect, for a change that claims to be picture-neutral: `11 of 11 fixtures identical`, exit 0.** Not run
here; it needs a change to compare. **Do now, on each laptop, once, with one build on both sides:**

```powershell
python tools/fixtures.py list
python tools/fixtures.py diff --base C:\path\to\build\Release\SupersonicEngine.exe --new C:\path\to\build\Release\SupersonicEngine.exe
```

**Expect:** `list` prints eleven entries (the two references, then the nine fixtures) each with a `shows:` line; `diff` prints
eleven `identical` lines, then `11 of 11 fixtures identical`, exit 0. That is the card's "a build against itself reports 0
differing pixels on all fixtures", which the selftest holds for one fixture on the cloud and the laptops have not run.
A line that is not `identical` here is a finding: the renderer is not repeatable on that GPU, or the two launches differ.

### L8: the record

Write down: the machines (Rule 6); the Python version; the device line of each `record`; the sizes of the pictures;
whether Release and Debug md5s matched on each GPU; the selftest counts; the cross-GPU lines of L6 verbatim; which of the
editor viewport's artefacts (cream cube, translucent pillar, the grid through objects) L5 showed on each GPU; the commands you ran, verbatim, and which of them the machine rather than the code
prevented.

## Owner decisions this document does not make

- **Commit the laptops' baselines?** Default: not to `main` until the owner has seen L5 and L6. A repository with only the
  cloud's baseline gates nothing on a laptop until it records; that is intended.
- **Commit fixture PNGs?** Default: no (md5s only: PNGs churn on every Mesa update and bloat the repository).
- **Should `tools/check.sh fixtures` join the pre-push hook?** The card says no: it needs a second tree and several minutes (4 minutes 28 seconds measured, 4 minutes 3 seconds before the pictures were game-sized).
- **The editor viewport's drawing.** One lit drawable cream, the others translucent with the grid through them, from the
  viewport's first resize: an editor defect on lavapipe that the fixtures no longer touch (they capture as a game), found
  because the first pass's baselines had it in them. Whether to investigate it, and whether a game that resizes its window
  can show it, is the owner's; nothing in `src/` was touched.
- **The references moved capture path.** `AllPasses` and `MainScene` are now game pictures, so the 11 November md5s are
  history, not a standing comparison. Whether a gate on the editor's picture is wanted as well is the owner's (`verify-frames.sh`
  still captures the editor and compares two runs of one binary).
- **The hemisphere check is not delivered.** `tests/test_environmentmap.cpp` promised a rendered check that a constant
  environment reproduces the analytic hemisphere it replaces; `ibl_flat` is a recorded md5 of a constant WARM environment and
  nothing compares it with the hemisphere. It needs a tolerance and a device (beside `test_gpupass`), not an md5: open.
- The `Co-Authored-By` and `Claude-Session` trailers on these commits are the harness's, as on F8's; the detailed plan says the
  owner's commits carry none and that the owner's written rule wins. Strip them or keep them before the branch merges.

## How to report

Append to Outcome below, on `local-verification-f13`: surprises first, then each step with its numbers, then the commands
you ran. Say "not run" with the reason for anything you did not do. Say which of the expectations in the table held and
which did not.

## Outcome

*(empty until the local agent runs)*
