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
**`ab1f42e`** (the four F13 commits are `2d31f9b` the scenes and the CPU suite, `31edecc` the tool and the `fixtures`
step, `32698a8` the measured wall time and the baseline's format, `ab1f42e` a failing check keeping its exit code
through `xvfb-run`; the commit after `ab1f42e` adds the cloud's baseline and documents only). Wherever this document
says `ab1f42e` it means that code. Nothing has been
pushed to `main`, no tag exists, no game has moved its pin.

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
   machine: report it as that, with the exit code. The tool runs the engine about fifty times per `selftest`: if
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
  to see the feature change the picture, what each picture should show). `ibl_flat` (a constant warm HDR),
  `probe_box` (a probe with two spheres inside it and two outside), `spot_shadow`, `sun_noshadow` (the roadmap's
  probable-defect case: ONE directional that does not cast, plus a casting spot), `cutout` (alpha holes that also cut
  the shadow), `skinned_caster` (two clips), `light2d_sprite`, `light2d_standup_gloss`, `sprites_displayencoded` (the
  shape both live games render: DisplayEncoded, Alpha, Additive and Premultiplied quads, Rgb565). Two assets: a flat
  8x4 Radiance file and a texture with transparent holes. The roadmap's tenth, 2D shadows, is not here: Light2D
  shadow strips are runtime-only and cannot be written in a scene file, so `test_gpupass` covers them.
- `tests/test_fixturescenes.cpp`: the CPU suite (274 checks). Each scene loads and holds what its tags claim, and
  *loses the claim* when the feature is taken out of a fresh load of it; AllPasses and MainScene satisfy none of the
  tags that mark the gap; the committed baselines name exactly the catalogue's entries.
- `tools/fixtures.py`: `list`, `record`, `check`, `diff`, `selftest`. A baseline is an md5 per fixture keyed by the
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
under Xvfb, validation layer 1.3.275, Python 3.13, with 2 jobs on a shared 4-CPU box:

- **Build:** every target, `-Wall -Wextra -Werror`: no warning. **All 70 ctest entries pass** (69 suites and
  `test_reporttext`) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`; `test_fixturescenes` is 274 checks, 0
  failures. `tools/check.sh docs` passes (69 suites).
- **Recorded on lavapipe**, in the validation tree with the clean-exit line in every run, and each picture twice,
  byte for byte equal (1280x720 window, the picture is the 755x389 editor viewport):

  | Entry | frames | md5 |
  |---|---|---|
  | AllPasses | 40 | `11a10ad1b6c68960ac75198c72a1fd71` |
  | MainScene | 120 | `f640f118318094bd8cd70f81d1b8efa2` |
  | ibl_flat | 12 | `e2147249478c40ee77f76b2aa78152ab` |
  | probe_box | 12 | `7d33831ecaf1eef205c7624a052a7ac4` |
  | spot_shadow | 12 | `e386f627214b146dd8694aa1620c588b` |
  | sun_noshadow | 12 | `2650322164b3bbdda0d4e140a1da333c` |
  | cutout | 12 | `7e61b5ca302512cbdd03bf1372c8e3c5` |
  | skinned_caster | 12 | `6bf2c006d5cf16f03ffa7d309f293edb` |
  | light2d_sprite | 12 | `0ffb26b5d6e025a02a9daf0eef9f6217` |
  | light2d_standup_gloss | 12 | `229fdd82c3098c152d3cea108c656034` |
  | sprites_displayencoded | 12 | `a0ae3fbcf5d5bddb57ad9b6c4b464609` |

  Recorded three times (at `31edecc`, `32698a8` and `ab1f42e`) with the same md5s each time. **The AUTO Release tree (layers off) gave the
  same md5 and the same PNG bytes for all eleven** as the validation tree, which is the evidence for keying
  baselines by device alone and not by whether the layers were on.
- **Is the old gate still the gate?** The 11 November handoff recorded AllPasses `11a10ad1...` and MainScene
  `5d846b4e...` against the engine at `4261485`. **AllPasses is unchanged** at this commit, after 44 commits
  including the physics rewrite. **MainScene moved** to `f640f118...`. Not bisected: AllPasses's two rigid bodies are
  still falling at frame 40 and MainScene's two have come to rest by frame 120, so the moved picture is consistent
  with the friction, restitution and sleeping changes and with nothing in the renderer, which AllPasses would show.
  That is an inference, not a measurement.
- **`tools/fixtures.py selftest`**: 44 checks, 0 failed (`tools/check.sh fixtures` end to end with the layers on: 2 minutes 35 seconds on a quiet box, 4 minutes 3 seconds with another agent
  compiling beside it). It shows a byte flipped in a copy of a rendered picture is exactly one differing pixel at the
  place; the same pixels in a differently filtered file are identical; a different window (1180x700) differs;
  **every fixture's flip changes its picture** (the covered feature taken out, e.g. `ibl_flat` with no environment:
  293,695 of 293,695 pixels; `probe_box` with no probe: 18,497, inside (125,124)-(342,229); `spot_shadow` with the spot
  not casting: 1,135; `sun_noshadow` with the sun casting: 4,729; `cutout` with no cutoff: 10,563; `skinned_caster`
  with no animators: 47,128; `light2d_sprite` with the lamp off: 206,517; `light2d_standup_gloss` upright off: 33,437
  and gloss off: 23,028; `sprites_displayencoded` as LinearHdr: 293,695, with no Rgb565: 293,559, with the additive quad
  as Alpha: 28,561); no baseline exits 77; an altered md5 fails naming the fixture, also when the run is relaunched under an
  xvfb-run that exits 5 (it does, on its own, when its cleanup races the X server: it twice replaced a failing check's 1);
  a log without the clean-exit line fails `--require-validation`.
- **Failing first, and mutation-checked.** The suite failed with the catalogue absent (1 check, 1 failure). The
  selftest's first full run failed 1 of 41: the gloss flip of `light2d_standup_gloss` rendered an identical
  picture (the default Light2DEye is the lamp mirrored across y = 0, which sits behind sprites that face the lamp from
  below), so the fixture was re-laid until all three of its flips change the picture. Mutations each fail exactly the
  case that guards them: for the suite, a spot edited to not cast, the `.hdr` moved away, an opaque cut-out texture, a
  `RigidBody` in a fixture, a catalogue edit without re-recording, a damaged baseline md5; for the tool, the Paeth
  predictor, the repeatability check, the validation requirement, the size comparison, the inside/outside count, the
  signature source, a `check` that never reports a moved md5, a `check` with no baseline that passes, a relaunch that
  returns xvfb-run's status.
- **ASan, UBSan and LSan:** `test_fixturescenes` in the sanitizer tree (`RelWithDebInfo`), 274 checks, no report, through
  ctest and by hand. The other suites were not rebuilt there: nothing else changed.

**Not checked here, and so your list:** anything under MSVC (`/W4 /WX` has never seen the suite), any real GPU (the
baselines are lavapipe pixels, a same-machine oracle), the editor viewport's size under Windows (DPI scaling
may change it, which would make two machines' pictures different sizes), the tool under Windows Python, the
validation layers' version on the laptops, and the **eyes** check, which no agent can do.

## A finding the fixtures made, which you are asked to look at

**One lit drawable per static scene is drawn cream, whatever its material, from the second or third frame on.**
Found while lighting the fixtures: a floor and a cube and a sphere under a spot rendered the floor a uniform pale
yellow (230, 215, 164) however its albedo or the lights were changed (a black albedo gave the same value), while
the cube and sphere looked translucent. The facts, all on lavapipe, in the Release tree and in the validation tree
alike (identical md5s), so it is not layer-dependent and it is deterministic:

- It is **one drawable**, and which one follows the order the drawables were created in: with N cubes and no floor it
  is always the third from last (N = 2: none; N = 3, 4, 5, 6: the first, second, third, fourth). Reversing the entities
  in the file moves it. A hidden fourth renderable moves it. Its colour hardly depends on its albedo (red gives
  (234, 216, 166), blue (232, 219, 180)) or roughness or position.
- It is **absent in frame 1** and, for the scene tried, present from frame 2 or 3 on (`spot_shadow` without its
  decoy: dark at frames 1 and 2, cream from 3).
- It is **in the reference scenes already**: in `AllPasses` the tall cream slab on the left is `Bender (Skinned)` (it
  should be orange; deleting it makes `Falling Sphere`, the next, glow cream and bloom). `MainScene`'s picture has a cream
  glowing slab at its right that looks the same (not examined). The AllPasses md5 `11a10ad1...` of 11 November includes it.
- **A hypothesis, not verified:** every observation fits the drawable the renderer records as the third instance of
  the frame (draws sharing a mesh and a material set are one instanced draw, and the opaque pass walks the registry
  newest first), with its per-instance record read wrongly. Nothing was read from the GPU, and why a third record would
  be special is not understood.
- **Not examined:** whether it happens on a real GPU, or in a game's picture (a game runs without the editor).
  2D unlit sprites did not show it.

What the fixtures do about it: every lit 3D fixture has a small cube called `Decoy`, placed out of the way as the
third-from-last drawable, so the objects the fixture is about are drawn as authored. The decoy is the cream cube you
will see in `ibl_flat`, `probe_box`, `spot_shadow`, `sun_noshadow`, `cutout` and `skinned_caster`. If the cause is
fixed the decoy turns grey and every one of those md5s moves, which `diff` will show: that is the gate working. The
fix is not F13's and nothing in `src/` was touched.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| MSVC `/W4 /WX` build of `test_fixturescenes`, Debug and Release | zero warnings | GCC `-Wall -Wextra -Werror` is clean; MSVC has not seen it |
| `ctest -R test_fixturescenes` on the laptop | exit 0, `274 checks, 0 failures` | CPU only, no device; it reads the repository root |
| `python tools/fixtures.py list` | eleven entries, the two references then the nine fixtures, each with a `shows:` line | |
| `python tools/fixtures.py selftest --require-validation --exe <engine>` | `44 checks, 0 failed` on Linux; 43 on macOS and 42 on Windows (the wrapper-script control is POSIX only, the xvfb-run one Linux only), 0 failed | nothing in it depends on the picture size |
| `record --require-validation` with a Debug exe and the layers installed | writes `tests/fixtures/baseline/<device>.json` with `"validation": true` | the Debug tree turns the layers on by itself |
| `check --require-validation` straight after | exit 0, `11 picture(s) match the baseline` | two runs on one machine are byte-identical |
| The same `check` with a Release exe built without the layers | exit 0 without `--require-validation` and **identical md5s**; with `--require-validation` it exits 1 saying `validation layers were not loaded` | pictures are the same with the layers on and off; the requirement is the gate |
| `diff --base-dir <a> --new-dir <b>` on the same folder twice | `11 of 11 fixtures identical` | the comparison is of pixels |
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

**Expect:** zero warnings; `274 checks, 0 failures` in both configurations. A warning in `tests/test_fixturescenes.cpp`
is fixed in that file only and reported. A failure naming `tests/fixtures/` as missing means ctest ran from the wrong
directory (the suite's working directory is the repository root; a Visual Studio generator may need
`WORKING_DIRECTORY` honoured: report it). The two `AssetDatabase` lines the suite prints (references that carry an
identity no asset answers to) are the scenes loading without the asset scan and are not a finding.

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

If the picture sizes the lines print are not 755x389, record the sizes: the editor viewport follows the editor's layout
and the display scaling, and then L5 compares pictures of different sizes, which `diff` reports as a difference of size and
nothing more.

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

**Expect:** `42 checks, 0 failed` on Windows (43 on macOS, 44 on Linux). It takes a few minutes: it renders every fixture and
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
background (`sprites_displayencoded`). **And one cream cube in each lit 3D picture: the decoy.** Say whether the
finding above shows on the laptop's GPU: delete the `Decoy` entity from a scratch copy of `spot_shadow.scene` and run

```powershell
C:\path\to\build\Release\SupersonicEngine.exe --hidden --fixed-step --frames 12 --window 1280x720 --scene C:\fx\nodecoy.scene --screenshot C:\fx\nodecoy.png
```

and look at the red cube at the centre. **Expect nothing in particular: that is the question.** Cream on the laptop
too means the cause is not lavapipe's; red there means it is, and the decoy is harmless either way.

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
here; it needs a change to compare. Try it once on a build against itself to see the shape of the output:
`11 of 11 fixtures identical`.

### L8: the record

Write down: the machines (Rule 6); the Python version; the device line of each `record`; the sizes of the pictures;
whether Release and Debug md5s matched on each GPU; the selftest counts; the cross-GPU lines of L6 verbatim; whether the
cream cube appeared on each GPU; the commands you ran, verbatim, and which of them the machine rather than the code
prevented.

## Owner decisions this document does not make

- **Commit the laptops' baselines?** Default: not to `main` until the owner has seen L5 and L6. A repository with only the
  cloud's baseline gates nothing on a laptop until it records; that is intended.
- **Commit fixture PNGs?** Default: no (md5s only: PNGs churn on every Mesa update and bloat the repository).
- **Should `tools/check.sh fixtures` join the pre-push hook?** The card says no: it needs a second tree and four minutes.
- **The cream drawable.** It is an engine question the cloud lane found and did not take on: the fixtures work around
  it with a decoy. Whether to investigate it before the first shader edit that the fixtures are meant to gate is the
  owner's.
- The `Co-Authored-By` and `Claude-Session` trailers on these commits are the harness's, as on F8's; the detailed plan says the
  owner's commits carry none and that the owner's written rule wins. Strip them or keep them before the branch merges.

## How to report

Append to Outcome below, on `local-verification-f13`: surprises first, then each step with its numbers, then the commands
you ran. Say "not run" with the reason for anything you did not do. Say which of the expectations in the table held and
which did not.

## Outcome

*(empty until the local agent runs)*
