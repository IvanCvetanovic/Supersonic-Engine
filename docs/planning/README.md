# Planning records

**Note, 1 January 2027.** The branch `claude/beautiful-cray-qs85oy` was released as `v0.9.0` on `main` and deleted, and so were the other branches (new work is on `develop`). Where this folder names one of them, read `main`; the commits named are all in it, except the two shader branches' own, kept as the tags `archive/shaders-wave-6-1` and `archive/shaders-wave-6-2`.

Working documents that decided what got built, kept because the *reasoning* is
the part that does not survive in a commit message. A commit says what changed.
These say what was considered and rejected, and on what evidence — which is the
thing you need when the question comes back around in six months.

**These are dated records, not live documents.** Nothing here is maintained
against `HEAD`, and some of it is wrong by now on purpose: a plan is a snapshot
of what was believed at the time it was written, and editing one to agree with
what shipped destroys the only useful thing about it.

**The live list is the Roadmap in [README.md](../../README.md#roadmap).** If this
directory and that section disagree, that section is right.

| Document | Date | What it is |
|---|---|---|
| [2026-08-19-findings.md](2026-08-19-findings.md) | 19 Aug 2026 | A consolidated audit of the engine — correctness defects, architectural debt, missing capability, infrastructure — with the six workstreams it was sorted into |
| [2026-08-19-two-games.md](2026-08-19-two-games.md) | 19 Aug 2026 | Whether this engine could host two real games that already exist, read from their source. The reasoning behind Phases 8–14 |
| [2026-08-19-plan.md](2026-08-19-plan.md) | 19 Aug 2026 | The execution plan: Phases 0–14, their ordering constraints, and a status block written as the work ran |
| [2026-08-22-gap-audit.md](2026-08-22-gap-audit.md) | 22 Aug 2026 | A verification pass over the whole engine asking what is left, with every claim tied to a file and line |
| [2026-08-27-engine-roadmap.md](2026-08-27-engine-roadmap.md) | 27 Aug 2026 | What to build next and what not to, ordered by the finding that the determinism work was nearly done. Its Phase 5 table is the list of things deliberately not being built, with a reason per line |
| [2026-08-28-determinism-audit.md](2026-08-28-determinism-audit.md) | 28 Aug 2026 | What the determinism story was actually missing. Falsifies the premise the 27 August roadmap is ordered by, with the test that says so |
| [2026-08-28-competing-with-godot.md](2026-08-28-competing-with-godot.md) | 28 Aug 2026 | What it would take to compete with Godot on versatility and performance, costed in one-person weeks. Led by the finding that the engine's differentiator is unenforced by CI and blind to the only game in the tree |
| [2026-09-10-migration-readiness.md](2026-09-10-migration-readiness.md) | 10 Sep 2026 | Whether Wolf Brigade, HUSK and Magic Portals Remake can start moving onto the engine, read from all four trees - and what a first Linux build on a second machine found: a compiler crash, a fixture that only worked on MSVC, and determinism that does not cross to glibc |
| [2026-09-10-cross-platform-determinism.md](2026-09-10-cross-platform-determinism.md) | 10 Sep 2026 | Making the determinism claim hold across C runtimes. It measures which libm call parts Windows from Linux first (an `atan2f` on tick 29, where glibc is the one an ulp off), then replaces libm on the simulation path with functions IEEE pins down everywhere |
| [2026-09-19-engine-as-a-dependency.md](2026-09-19-engine-as-a-dependency.md) | 19 Sep 2026 | What a game's build took from this tree without naming it, before the three ports moved to repositories of their own: targets defined twice, C++20 and the platform definition held only by the directory, the test rule reached by path, and shaders found only from the engine's root. Then the engine handing those over - the top level deciding what builds, a harness target and `supersonic_add_test`, and one rule for where a game's files resolve from - proven to change no compile line but a spelling and no picture |
| [2026-10-01-engine-hardening-plan.md](2026-10-01-engine-hardening-plan.md) | 1 Oct 2026 | What can be improved without changing anything a game sees, from three read-only audits and a baseline build (57 of 58 suites pass; `test_jobs` is flaky under load). Splits the work by whether a game could notice: housekeeping, defects on inputs that already fail, bit-identical speedups, and the items held for the owner's decision. Phases 0 and 1 have since been carried out; the Outcome section at the end of the file records what was done, where it differs, and what was not checked |
| [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md) | 11 Nov 2026 | What a branch of improvements changed, what was and was not checked on a Linux box with only a software Vulkan device, and the ordered checklist for the local run that can check the rest: MSVC, a real GPU, the pictures and replays of the shipped games against the original engine, the editor by hand. Ends in an Outcome section for that run to fill in |
| [2026-11-19-owner-decisions.md](2026-11-19-owner-decisions.md) | 19 Nov 2026 | What the owner decided in one conversation: a universal engine measured by capability, breaking changes allowed and recorded in UPGRADING.md, determinism kept as the default (the property, not the values), a small speed suite as a guardrail, and what is still open |
| [2026-11-19-capability-matrix.md](2026-11-19-capability-matrix.md) | 19 Nov 2026 | Supersonic against Godot, Unity and Unreal across 19 domains (633 rows, each re-checked by an independent agent), what is missing for a 2D platformer, a 3D strategy game and a 3D shooter, 34 ranked gap items with what is already built and what remains, waves, and 16 decisions for the owner. Competitor columns are recollection and the costs are guesses; read its section 6 first |
| [2026-11-19-capability-matrix-rows.md](2026-11-19-capability-matrix-rows.md) | 19 Nov 2026 | The 633 rows behind that document, one table per domain |
| [2026-11-19-frontier-rendering-roadmap.md](2026-11-19-frontier-rendering-roadmap.md) | 19 Nov 2026 | The rendering lane: foundations F0-F14, a look layer, a 2D/mobile niche and a frontier slice (TAA, upscaling, ray-query shadows, GI), as three paths costed in person-weeks with their prerequisites. Written before the local-agent and breaking-change decisions; competitor lists unchecked |
| [2026-11-27-detailed-plan.md](2026-11-27-detailed-plan.md) | 27 Nov 2026 | The detailed plan toward a universal engine, read against the code: the order of work (the merge of the two engine lines first), 25 design cards for Waves 0 to 2, item-level entries for Waves 3 to 5, 58 costed capabilities the first analysis could not see, a deterministic-parallel-simulation research item, the decisions it asks of the owner, and what it did not check. Nothing in it is started; it waits for the owner's go. The cards and entries live in [2026-11-27-plan/](2026-11-27-plan/README.md) |
| [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md) | 27 Nov 2026 | The status table for that plan, one row per item. Unlike the records around it, this is the one planning file made to be edited as the work runs |
| [2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops after the two engine lines were merged: what the merge is, what the cloud ran and did not, the expectation of every comparison written down before it runs, and the ordered checklist. Its Outcome is empty until that run |
| [2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops for the GPU-pass test harness (F8): what the harness and `test_gpupass` are, what the cloud ran and did not (check counts per setting, the four controls of `tools/check.sh validation`), the expectation of every step written down before it runs, the commands for MSVC, both GPUs, the validation layers, synchronization validation and its deliberate-hazard control, and the Magic Portals link, plus the LeakSanitizer report that is Mesa's and not F8's. Its Outcome is empty until that run |
| [2026-11-28-f3-local-handoff.md](2026-11-28-f3-local-handoff.md) | 28 Nov 2026 | What the owner's PC runs for the trusted shader build path (F3): what the job table, the compiler pin, the lock and `tools/shaders.sh` are, what the cloud ran and did not (the test under CMake 3.20.5, 3.28.3 and 4.3.1, 34 mutants of the tool, the guard through a real configure, scratch blobs against committed blobs by picture), the expectation of every step written down before it runs, and the ordered checklist: the pin's text, the tool under both of the PC's CMakes, 18 of 18 blobs identical with `frag_compact.spv` the one never compared, the lock's rows, the negative controls and the squash onto a moved main. Its Outcome is empty until that run |
| [2026-11-28-f13-local-handoff.md](2026-11-28-f13-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops for the fixture suite (F13): what the nine fixture scenes, `test_fixturescenes` and `tools/fixtures.py` are, what the cloud ran and did not (including the md5s it recorded and the old gate's answer), what review found about the first pass's editor-viewport captures (the cream drawable is the editor's, not the scenes'), the expectations written first, and the checklist (MSVC build, `record` and `check` on each laptop, the eyes check, the cross-GPU diff). |
| [2026-11-28-s28-local-handoff.md](2026-11-28-s28-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops for the performance guardrails (S28): what `SimCounts`, the speed suite (four fixed scenes counted exactly, `speed_bench`, `tools/speed.py`), the GPU pass timers and the capture labels are, what the cloud ran and did not (including the counts a laptop must reproduce exactly and the finding that the validation layers do not call an unclosed label region an error), the expectations written first, and the checklist (the MSVC build and `test_speed` in both configurations, `check` on each laptop as the first cross-compiler check of the counts, each laptop's baseline and `[Gpu]` numbers, the MSVC allocation ceilings, validation, a capture with the names, the calibration against the games). Its Outcome is empty until that run |
| [2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md) | 28 Nov 2026 | What the local agent checks for the script ABI 14.0 and the tick-scope fixes (S4): what a game and a plugin see, what the cloud ran and did not (suite counts, the mutations, a hand-edited mouse recording driving a real plugin through the real app), the expectation of every step written down before it runs, and the commands for MSVC, the plugin target's warning flags and their negative control, the Windows hot-reload loop with a real DLL including a stale plugin, the cross-CPU mouse replay with its two controls, mouse look by eye at two refresh rates, and both games. Its Outcome is empty until that run |
| [2026-11-28-s22a-local-handoff.md](2026-11-28-s22a-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops for the physics debug view (S22a): what `--debug-draw`, `DebugDraw`, the overlay list of `WorldShapes` and the second shape pipeline are (and that the script ABI block is deliberately not built), what the cloud ran and did not (the emitter held to the solver by probes just outside and just inside every drawn face, the overlay pixels against colours worked out by hand, the validation step's probes with their control, the 30 Hz zero-tick smoke), the expectation of every step written down before it runs, and the commands for MSVC, both GPUs under the layers (the compact-scene overlay run included), the flag-off picture diff on each laptop, the replay with the view on, a hull-heavy scene and the eyes questions about the palette. Its Outcome is empty until that run |
| [2026-11-28-s6-local-handoff.md](2026-11-28-s6-local-handoff.md) | 28 Nov 2026 | What the local agent checks for names, groups, lookup and signals for scripts (S6): what a game and a plugin see (groups in the scene, the canonical lookup order, events one tick later in a total order, ABI 14.1), what the cloud ran and did not (suites, replay of `MainScene` and the new `SignalDemo` scene with the real plugin, 22 mutations and the one the replay cannot catch), the expectations written down first, and the checklist: MSVC, the `SignalDemo` replay across the two CPUs with the control, the Inspector's chips by eye, both games. Its Outcome is empty until that run |
| [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) | 28 Nov 2026 | What the local agent checks for time control (S7): what a game sees (the dial, the three rules, the world hold, ABI 14.2, a stalled replay that now fails), what the cloud ran and did not (suite counts, 37 mutations, `TimeStutter`'s recorded checkpoints and the app-wiring mutations, the stalled-replay run before and after), the expectation of every comparison written down before it runs, and the checklist for MSVC, the two CPUs, the editor by eye and both games |
| [2026-11-28-s8-local-handoff.md](2026-11-28-s8-local-handoff.md) | 28 Nov 2026 | What the local agent checks for the random service and the legs of the determinism proof (S8): what a game sees (named, salted streams on one portable generator, in the state hash once drawn from, a seed that travels with a recording, the engine's particles on a keyed stateless draw, ABI 14.3), what the cloud ran and did not (every suite on GCC 13.3 and Clang 18.1.3, four replays pinned to their checkpoints on both engines, the seed probe through the real app, eight mutations), the expectation of every comparison written down before it runs, and the checklist: MSVC and the two CPUs for the pinned legs, the cross-CPU replay, the seed by hand, the fountain by eye, both games, and the commands that close libc++, arm64, macOS and Android when something exists to run them on |
| [2026-11-28-s9-local-handoff.md](2026-11-28-s9-local-handoff.md) | 28 Nov 2026 | What the local agent checks on the owner's laptops for the present mode, the frame limiter and the cursor (S9): what a game sees (`--present` and a mid-run switch that rebuilds the swapchain once, `--max-fps` and its one log line, `CursorMode::Confined` with `--cursor-mode` and script ABI 14.4, and the engine owning the pointer's shape so ImGui stops writing it), what the cloud ran and did not (the pure decisions and the limiter against a made-up clock, a focused packaged game under Xvfb counting 598 overrides without the fix and 0 with it, the validation step's new probes), the expectation of every step written down before it runs, and the checklist: the first compile of the Windows sleep, each laptop's offered modes, every preference under the layers with synchronization validation, the limiter at 30, 60 and 144 Hz windowed and hidden, the cursor baseline pair that decides whether the ImGui override is real on Windows, the fence by hand, tearing by eye and a minimise during a switch. Its Outcome is empty until that run |
| [2026-11-28-measured-determinism-legs.md](2026-11-28-measured-determinism-legs.md) | 28 Nov 2026 | The legs of the cross-platform determinism proof as measured, by machine, compiler and constant: what is pinned and where, which legs agree at the moved `kCanonical` (GCC 13.3, Clang 18.1.3 and GCC 15.2 on x64 Linux, and MSVC's Debug build in CI), which were measured only at the old value (arm64), and which have not run (libc++, macOS, Android), with what was searched for libm on the simulation path |
| [2026-12-05-s3-local-handoff.md](2026-12-05-s3-local-handoff.md) | 5 Dec 2026 | What the local agent checks on the owner's PC and laptops for the query layer (S3): what a game sees (the old queries answering about the shapes the solver collides, `RaycastAll`, `OverlapShape`, `OverlapPoint`, `QueryFilter`, ABI 14.7, written as 14.5 on its branch), what the cloud ran and did not (the oracle, the solver differential, the mutants and sweeps in [2026-12-05-s3-mutants](2026-12-05-s3-mutants/README.md), the review pass's findings and what became of each), the expectation of every comparison written down before it runs, the checklist for MSVC, the trail's three numbers across CPUs, `physics_bench` on each laptop, the plugin ABI with a real library, both games with and without `approximateShapes`, and the complete list of Wave 0 work still waiting on a laptop. Its Outcome is empty until that run |
| [2026-12-06-x1-local-handoff.md](2026-12-06-x1-local-handoff.md) | 6 Dec 2026 | What the local agent checks on the owner's PC and laptops for the shape casts (X1): what a game sees (`ShapeCast` and `ShapeCastAll` with a resting band, an accept hook and terrain in the solver's own model; `Manifold::axisOverlap`; `Heightfield::ForEachTriangle` and `ForEachVertex`; ABI 14.7 `shapeCast`, written as 14.5 on its branch), what the cloud ran and did not (the two oracles, the mutants and the sweep, the settled-body depth), the steps for MSVC, the second CPU's corpus hash, `physics_bench` scene E, the real plugin load and both games, and the list of Wave 0 handoffs still open |
| [2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md) | 12 Dec 2026 | What the local agent checks on the owner's PC and laptops for the UI layout and presentation card (S13), stages 1 to 4 and 7: what a game sees (a world-space `UIText`, `UIScaleSettings`, a HUD image by asset path, named UI fonts with a per-script fallback chain, `BitmapFont` reading UTF-8), what the cloud checked, what it could not implement (stages 5 and 6) or test (MSVC, pictures read by eyes, HiDPI, a real GPU), and the checklist U1 to U15 |
| [2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md) | 13 Dec 2026 | What the local agent checks on the owner's PC, laptops and a pad for the UI widgets and integration card (S14): what a game sees (`ViewportInfo::pointerOverGame` false while the UI owns the pointer, `blocksGame`, a toggle, a radio group, a slider, a button's skin, a widget's value recorded in the replay file's `uiv` segment (version 3) and `UI_VALUE_CHANGED`, opt-in pad and keyboard focus navigation, the script ABI's `ctx->widgets` block at 14.11, and the fixture settings menu), what the cloud checked, what it could not implement or test (MSVC, a real pad, touch, eyes on the editor, both games' pointer suites, a real GPU), and the checklist V1 to V13. [2026-12-13-s14-mutants/](2026-12-13-s14-mutants/README.md) holds its mutants and statement sweeps |

## Moved with their games

On 19 September 2026 the three game ports left `games/` for repositories of
their own, and the records that are about one game went with them, with their
history. They are dated records like the ones above: a link in one into this
repository means the engine as it was when the record was written.

| Document | Date | Now in |
|---|---|---|
| 2026-08-25-wolf-brigade-port.md | 25 Aug 2026 | [The-Wolf-Brigade](https://github.com/IvanCvetanovic/The-Wolf-Brigade), `supersonic/docs/planning/`. Phases 1, 2, 4 and 5 are engine work the port asked for; the README restates the one engine fact it was linked for |
| 2026-09-10-wolf-brigade-resync.md | 10 Sep 2026 | [The-Wolf-Brigade](https://github.com/IvanCvetanovic/The-Wolf-Brigade), `supersonic/docs/planning/` |
| 2026-09-10-husk-port.md | 10 Sep 2026 | [Test-Game](https://github.com/IvanCvetanovic/Test-Game), `supersonic/docs/planning/` |
| 2026-09-10-magic-portals-spike.md | 10 Sep 2026 | [Magic-Portals-Remake](https://github.com/IvanCvetanovic/Magic-Portals-Remake), `docs/planning/` |
| 2026-09-10-magic-portals-port.md | 10 Sep 2026 | [Magic-Portals-Remake](https://github.com/IvanCvetanovic/Magic-Portals-Remake), `docs/planning/` |
| 2026-09-11-magic-portals-remaster.md | 11 Sep 2026 | [Magic-Portals-Remake](https://github.com/IvanCvetanovic/Magic-Portals-Remake), `docs/planning/`. Many of its steps are engine changes, each also recorded in this repository's own commit |

The records that stay here and mention a game - the two-games reading, the
migration-readiness survey, the roadmaps - are about the engine, and so is
[2026-09-19-engine-as-a-dependency.md](2026-09-19-engine-as-a-dependency.md),
which records the move itself.

## What the two-games document changed

The most useful thing in this directory, and the least obvious. Two real games
were read — a 2D lane RTS in Godot and a deterministic 3D RTS in Rust/Bevy — and
the question asked was whether Supersonic could host them.

The answer reordered the roadmap. **None of the engine's famous limitations
blocked either game**: not the eight-light cap, not box-box-as-AABB, not the
missing CCD, not the missing navmesh. What blocked them was that the engine was
an *application with an editor fused into it*, and neither game is a scene —
both are programs. That is why Phase 8 is a layer seam rather than a rendering
feature, and why the work that looked most urgent from inside the engine turned
out not to be.

It also recorded a tension rather than silently acting on it: two items in the
gameplay workstream are actively *harmful* to a deterministic simulation, since
a script pushing a body the sim also owns is exactly the coupling that desyncs a
fixed tick.

## A caveat about the roadmap's opening claim

`2026-08-27-engine-roadmap.md` is ordered by a section called *The finding that
should decide the order*, which says the determinism work is "nearly finished"
and represents "the hard 80%". That is wrong, and the 28 August audit is the
record of how wrong.

The three components it points at are all well built. The mistake was inferring
from three good components that the property they exist to provide had been
achieved, without running the experiment. The experiment — load the same scene
twice and hash it — had never been written, and failed: the hash was seeded on
an EnTT handle including its recycle count, so every determinism claim the
engine made was scoped to one process that had loaded exactly one scene.

The roadmap's *ordering* survives this. Clock, then replay, then the small gaps
is still right. Its estimate does not.

## A caveat about the status block

`2026-08-19-plan.md` ends with a status block written while the work was
running, and it was written from intent rather than from verification. At least
one entry is wrong: it records Phase 5 as complete, and Phase 5's `Environment`
item — an irradiance cubemap and a prefiltered specular map — never shipped.
`shader.frag` still lights the ambient term from an analytic hemisphere.

That is worth knowing before trusting any other line in it, and it is why
the 22 August document ties every claim to a file and a line number instead.
